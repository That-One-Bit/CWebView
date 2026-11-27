/*
 * Console Input - a ModKit mod for Lost in Firefly Forest (mLIFF).
 *
 * WHAT IT DOES
 * The game reads the keyboard through window.onkeydown/window.onkeyup (the
 * GameMaker HTML5 runtime) and interacts through mouse clicks:
 *
 *   keyboard_check(37/38/39/40)  arrow keys   - move
 *   keyboard_check(65/68/87/83)  A/D/W/S      - move (same as arrows)
 *   mouse_check_button(1)        left click   - interact / pick up
 *
 * This mod listens to CWebView's raw console events ('cwvbutton') and feeds the
 * game exactly those inputs, so the game itself is untouched and the mapping
 * lives here where it can be changed per game.
 *
 * WHY THE RAW EVENT
 * The engine's own pad-to-keyboard shim is opt-in and generic. A game with
 * irregular input needs its own mapping, so the engine always raises
 * 'cwvbutton' (button id + down flag) and the mod decides what the game sees.
 */
(function () {
  'use strict';

  /* CWebView console button ids (CWV_CKEY_* in cwv_renderer.h). */
  var BTN = {
    UP: 1, DOWN: 2, LEFT: 3, RIGHT: 4,
    A: 5, B: 6, X: 7, Y: 8,
    L: 9, R: 10, START: 11, SELECT: 12,
    PLUS: 13, MINUS: 14, ONE: 15, TWO: 16
  };

  /* GameMaker key codes the game actually tests. */
  var KEY = {
    LEFT: 37, UP: 38, RIGHT: 39, DOWN: 40,
    ENTER: 13, ESCAPE: 27, SPACE: 32
  };

  /* button id -> { key, keyCode } for movement/actions that are keys. */
  var asKey = {};
  asKey[BTN.LEFT]  = { key: 'ArrowLeft',  keyCode: KEY.LEFT };
  asKey[BTN.RIGHT] = { key: 'ArrowRight', keyCode: KEY.RIGHT };
  asKey[BTN.UP]    = { key: 'ArrowUp',    keyCode: KEY.UP };
  asKey[BTN.DOWN]  = { key: 'ArrowDown',  keyCode: KEY.DOWN };
  asKey[BTN.X]     = { key: ' ',          keyCode: KEY.SPACE };
  asKey[BTN.B]     = { key: 'Escape',     keyCode: KEY.ESCAPE };
  asKey[BTN.START] = { key: 'Enter',      keyCode: KEY.ENTER };

  function log(msg) {
    try { if (typeof ModKit !== 'undefined' && ModKit.log) ModKit.log('[ConsoleInput] ' + msg); } catch (e) {}
  }

  /* The engine dispatches the event to window listeners AND to window.on<type>,
   * which is how the GameMaker runtime receives it. */
  function fire(type, key, keyCode) {
    var ev;
    try {
      ev = new KeyboardEvent(type, { key: key, code: key, keyCode: keyCode, bubbles: true });
    } catch (e) {
      ev = { type: type, key: key, code: key, keyCode: keyCode, which: keyCode };
    }
    try { window.dispatchEvent(ev); } catch (e2) { log('dispatch failed: ' + e2); }
  }

  function cursor() {
    var input = window.CwvInput;
    if (!input) return { x: 0, y: 0 };
    return { x: input.pointerX || 0, y: input.pointerY || 0 };
  }

  /* A press: click where the console cursor is.  The game's interaction is
   * mouse-driven, so this is the button that matters most. */
  function click() {
    var p = cursor();
    var types = ['pointerdown', 'mousedown', 'pointerup', 'mouseup', 'click'];
    for (var i = 0; i < types.length; i++) {
      var ev;
      try {
        ev = new Event(types[i]);
        ev.clientX = p.x;
        ev.clientY = p.y;
      } catch (e) {
        ev = { type: types[i], clientX: p.x, clientY: p.y };
      }
      try { window.dispatchEvent(ev); } catch (e2) { log('click dispatch failed: ' + e2); }
    }
  }

  function onButton(e) {
    if (!e || typeof e.button !== 'number') return;
    var btn = e.button;

    if (btn === BTN.A) {
      if (e.down) click();
      return;
    }

    var map = asKey[btn];
    if (!map) return;
    fire(e.down ? 'keydown' : 'keyup', map.key, map.keyCode);
  }

  window.addEventListener('cwvbutton', onButton);
  log('mapped: DPAD=move, A=interact, B=back, X=jump, START=confirm');
}());
