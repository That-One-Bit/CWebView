/**
 * Console input bridge for ModKit mods (CWebView, build 100).
 *
 * WHY THIS EXISTS
 * The engine's built-in pad-to-keyboard shim is opt-in (`enable-key-shim` in
 * cwv-args) because it only fits games with ordinary keyboard controls.  A
 * game with irregular input (mouse-only, custom gestures, its own on-screen
 * buttons) needs a per-game mapping instead - and that mapping belongs in a
 * mod, not in the engine.
 *
 * HOW TO USE IT
 * 1. Load this file from your mod (any ModKit loader works: it registers
 *    nothing global except `CwvConsoleKeys`).
 * 2. Call CwvConsoleKeys.bind(bindings) with the game's real controls.
 * 3. It listens to the engine's console button events and dispatches the
 *    keyboard/mouse events the game already understands.
 *
 * The engine delivers console input as DOM key events on window, so a mod can
 * either listen for them (below) or synthesise its own.  Nothing here touches
 * the game's files.
 */
(function (global) {
    "use strict";

    /* Console buttons the engine reports, in the engine's own key vocabulary. */
    var BUTTON_KEYS = {
        up: "ArrowUp",
        down: "ArrowDown",
        left: "ArrowLeft",
        right: "ArrowRight",
        a: "Enter",
        b: "Escape",
        x: "x",
        y: "y",
        l: "q",
        r: "e",
        start: "Enter",
        select: "Tab",
        plus: "+",
        minus: "-",
        one: "1",
        two: "2"
    };

    var KEYCODES = {
        ArrowUp: 38, ArrowDown: 40, ArrowLeft: 37, ArrowRight: 39,
        Enter: 13, Escape: 27, Tab: 9, " ": 32
    };

    /* Convert a console button name ("left", "a", ...) into the key event the
     * game should see.  Override per game with CwvConsoleKeys.map(). */
    var mapping = {};

    function reset() {
        var k;
        for (k in BUTTON_KEYS) {
            if (Object.prototype.hasOwnProperty.call(BUTTON_KEYS, k)) {
                mapping[k] = { key: BUTTON_KEYS[k], keyCode: KEYCODES[BUTTON_KEYS[k]] || 0 };
            }
        }
    }
    reset();

    function synth(target, type, key, keyCode) {
        var ev;
        try {
            ev = new KeyboardEvent(type, { key: key, code: key, keyCode: keyCode || 0, bubbles: true });
        } catch (e) {
            ev = { type: type, key: key, code: key, keyCode: keyCode || 0 };
        }
        if (target && target.dispatchEvent) target.dispatchEvent(ev);
        else if (global.dispatchEvent) global.dispatchEvent(ev);
    }

    /* Where the game listens.  Most games listen on window or document; a game
     * with a focused canvas listens on the canvas, so pass it explicitly. */
    var target = null;

    var CwvConsoleKeys = {
        /** bindings: { left: {key:"a"}, a: {key:" "}, ... } */
        bind: function (bindings) {
            var k;
            if (!bindings) return CwvConsoleKeys;
            for (k in bindings) {
                if (!Object.prototype.hasOwnProperty.call(bindings, k)) continue;
                mapping[k] = {
                    key: bindings[k].key || BUTTON_KEYS[k],
                    keyCode: bindings[k].keyCode || KEYCODES[bindings[k].key] || 0
                };
            }
            return CwvConsoleKeys;
        },

        /** Send the game's key events to this element instead of window. */
        target: function (element) {
            target = element || null;
            return CwvConsoleKeys;
        },

        /** Fire a press+release pair, for on-screen buttons a mod draws. */
        tap: function (button) {
            var m = mapping[button];
            if (!m) return CwvConsoleKeys;
            synth(target, "keydown", m.key, m.keyCode);
            synth(target, "keyup", m.key, m.keyCode);
            return CwvConsoleKeys;
        },

        /** Map a game's own control name onto a console button. */
        map: function (button, key, keyCode) {
            mapping[button] = { key: key, keyCode: keyCode || KEYCODES[key] || 0 };
            return CwvConsoleKeys;
        },

        mapping: function () { return mapping; },
        reset: function () { reset(); return CwvConsoleKeys; }
    };

    /* Listen for the engine's console keys and re-dispatch them through the
     * mapping.  A mod that wants a different vocabulary simply calls
     * CwvConsoleKeys.map() before the first frame. */
    var reverse = {};
    function rebuildReverse() {
        var k;
        reverse = {};
        for (k in mapping) {
            if (Object.prototype.hasOwnProperty.call(mapping, k)) {
                reverse[mapping[k].key] = k;
            }
        }
    }
    rebuildReverse();

    function onKey(type) {
        return function (e) {
            if (!e || !e.key) return;
            var button = reverse[e.key];
            if (!button) return;
            var m = mapping[button];
            if (!m || m.key === e.key) return;   /* no remap: leave it alone */
            synth(target, type, m.key, m.keyCode);
        };
    }

    if (global.addEventListener) {
        global.addEventListener("keydown", onKey("keydown"));
        global.addEventListener("keyup", onKey("keyup"));
    }

    global.CwvConsoleKeys = CwvConsoleKeys;
}(typeof window !== "undefined" ? window : this));
