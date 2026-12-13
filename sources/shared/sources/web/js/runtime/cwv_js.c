/* ============================================================================
 * FILE ORIENTATION: the JavaScript half of the web backend (Duktape 2.7).
 * Owns the JS context, the console ring, the DOM bindings the scripts see
 * (getElementById, addEventListener, textContent, style.cssText...), timers
 * and the fetch trampoline.  Parsing/layout live in cwv_html.c, styles
 * in cwv_css.c, painting in cwv_backend.c.
 * ============================================================================ */

/* M_PI is a non-standard extension and is absent in some VitaSDK C builds. */
#ifndef CWV_PI
#define CWV_PI 3.14159265358979323846
#endif

/*
 * ============================================================================
 *  Vita WebView - the JavaScript engine (cwv_js.c)
 * ============================================================================
 *
 *  This file gives the native renderer JavaScript support, using the same
 *  "registry table" pattern as the CSS and HTML sides:
 *
 *      CSS_PROPERTIES[]   (cwv_css.c)   one row per CSS property
 *      TAG_TABLE[]        (cwv_html.c)  one row per HTML tag
 *      JS_GLOBAL_METHODS[], JS_CONSOLE_METHODS[], JS_DOCUMENT_METHODS[],
 *      JS_ELEMENT_METHODS[]                  one row per JS function  < HERE
 *
 *  The interpreter itself is Duktape (https://duktape.org, MIT license), a
 *  tiny embeddable ES5.1 engine that compiles anywhere C99 does - including
 *  the Vita. Its whole implementation is vendored in src/backend/js/
 *  (duktape.c + two headers) and needs no other dependencies.
 *
 *  HOW A PAGE'S SCRIPTS RUN
 *  ------------------------
 *   1. backend_load() parses the HTML as usual (script tags are skipped by
 *      the parser), then calls js_harvest_and_run():
 *        - scans r->html for <script>...</script> blocks and copies them
 *          (external <script src=...> files are loaded and run too - the
 *          same resource loader as images/stylesheets)
 *   1b. every source (inline, external, eval) passes through the registered
 *       ES6->ES5 transform hook when one is installed (built-in provider)
 *        - if (and only if) at least one block exists, creates the Duktape
 *          context and registers the API below
 *        - evaluates each block; errors go to console.error, not a crash
 *   2. backend_update() calls js_tick() every frame, which runs due
 *      setTimeout/setInterval callbacks.
 *   3. Activating a button/link that has a JS "activate" listener calls the
 *      listener instead of / in addition to the default behavior (see
 *      renderer_focus_activate and backend_pointer_event in
 *      cwv_backend.c).
 *
 *  Pages WITHOUT scripts never allocate the JS context (r->js stays NULL) -
 *  every entry point here starts with a cheap NULL check, so script-free
 *  pages behave byte-identically to the pre-JS renderer.
 *
 *  SUPPORTED API (ES5.1 + this object model)
 *  -----------------------------------------
 *    console.log/info/warn/error(...)     ring buffer, dump via
 *                                          js_console_dump() (test harness)
 *    document.getElementById("id")        -> element or null
 *    document.querySelector("sel")         -> element or null
 *    document.querySelectorAll("sel")     -> array of elements
 *          (selectors: "tag", "#id", ".class", "tag.class", "tag#id.class",
 *           comma lists - exactly what the CSS engine supports)
 *    document.location.assign("page.html")  navigate
 *    el.textContent = t                   read/write text content
 *    el.value = v                         same, for <input>/<textarea>/<select>
 *    el.style.cssText = "color: red; ..."  SAME table as CSS - any property
 *                                          the CSS registry supports
 *    el.className = "cls"                set class + re-apply CSS rules
 *    el.hidden = true / false             display:none toggle
 *    el.addEventListener("click", fn)   runs when button/link activated
 *    setTimeout(fn, ms) / clearTimeout(id)
 *    setInterval(fn, ms) / clearInterval(id)
 *    window.innerWidth / window.innerHeight
 *
 *  >>> TO ADD A NEW JS FUNCTION <<<
 *      1. Write it:  static duk_ret_t js_my_thing(duk_context *ctx) { ... }
 *         (get arguments with duk_to_string/duk_get_int etc., return the
 *          number of JS return values pushed - usually 0 or 1)
 *      2. Add one line to the right table below:
 *             { "myThing", js_my_thing },
 * ============================================================================
 */

#include "core/cwv_renderer.h"
#include "core/cwv_log.h"
#include "core/cwv_gl.h"
#include "core/cwv_font8x8.h"
#include "core/cwv_platform.h"
#include "core/cwv_audio.h"
#include "web/js/runtime/duktape/duktape.h"

/* URL resolution lives in cwv_backend.c; scripts hand us relative refs
 * exactly like they hand them to a browser. */
extern void resolve_url(const char *base, const char *ref, char *out, size_t cap);

#include <time.h>

/* ---------------- limits (fixed-size, like the rest of the renderer) --- */
#define VW_MAX_SCRIPTS     16    /* inline <script> blocks per page */
#define VW_MAX_CONSOLE_LINES 64    /* console ring buffer lines */
#define VW_CONSOLE_LINE   256

/* (110) Count of canvas drawing calls, for diagnostics: "renders nothing" and
 * "never calls a drawing API" look identical on screen. */
unsigned long g_cwv_canvas_ops = 0;
unsigned long js_canvas_op_count(void) { return g_cwv_canvas_ops; }

/* (105) defined with the event helpers, used by the script loader above it */
static void js_report_error(CwvRenderer *r, const char *where);
/* (107) defined with the script loader; appendChild runs a dynamic <script> */
static int  js_run_source(CwvRenderer *r, const char *source, const char *origin);
#define VW_MAX_TIMERS      16
#define VW_MAX_RAF         8     /* (97) rAF callbacks per frame */
#define VW_MAX_LISTENERS  128

/* The renderer-side half of the JS runtime.  The other half (functions,
 * timers, listeners) lives inside the Duktape heap, referenced by string
 * keys we keep here. */
struct CwvJs {
    duk_context *ctx;

    /* inline scripts harvested from the page, in source order */
    char *scripts[VW_MAX_SCRIPTS];
    int script_count;

    /* console ring buffer (oldest line falls off the end) */
    char console[VW_MAX_CONSOLE_LINES][VW_CONSOLE_LINE];
    int console_count;
    /* DevTools-style repeat counts: a line identical to the one before it
     * bumps its counter instead of taking a new slot, so a page that spams
     * the same error every frame does not flush the ring. 255 = capped. */
    unsigned char console_repeats[VW_MAX_CONSOLE_LINES];
    int console_errors, console_warns;

    /* timers: setTimeout/setInterval. fn_key is the property name under
     * which the callback function is stored in the JS global "__vw_timers"
     * object (C never touches JS object lifetimes that way). */
    struct {
        int active;
        int is_interval;
        unsigned long long next_ms;   /* when to fire (ms) */
        unsigned long long period;    /* setInterval period, else 0 */
        char fn_key[16];
    } timers[VW_MAX_TIMERS];

    /* (97) requestAnimationFrame callbacks: fired once per rendered frame by
     * js_tick(), stored under the JS global "__vw_raf".  Games need this;
     * before it existed every game loop fell back to setTimeout and stuttered. */
    struct {
        int active;
        char fn_key[16];
    } raf[VW_MAX_RAF];

    /* "activate" listeners: node index -> callback, stored the same way
     * under the JS global "__vw_events". */
    struct {
        int node_index;      /* element index, or -1 for window/document */
        char type[16];       /* (99) "click", "keydown", "custom", ... */
        char fn_key[16];
    } listeners[VW_MAX_LISTENERS];
    int listener_count;

    /* (109) Image loads complete on the NEXT tick, not inside the src setter.
     * A browser fires onload asynchronously, so `img.src = url; img.onload =
     * fn;` works - the handler is attached before the event.  Firing
     * synchronously broke exactly that ordering and left asset loaders
     * waiting for an onload they had attached one line too late. */
    int img_pending[64];
    char img_pending_type[64][24];   /* "onload", "onerror", "oncanplaythrough" */
    int img_pending_count;
};

/* Milliseconds since boot.  clock() is portable C and works on the Vita;
 * scripts only need "did the timer expire yet", not wall-clock accuracy. */
static unsigned long long js_now_ms(void) {
    /* (113) WALL clock, not CPU time.
     *
     * clock() counts processor time, so a page that sleeps or waits for vsync
     * sees its clock crawl: setTimeout(fn, 16) fires long after 16 ms, and any
     * game loop that schedules itself through timers stalls.  mLIFF's frame
     * pump did exactly that and froze one frame after entering its main loop.
     * CLOCK_MONOTONIC is available on the POSIX ports; where it is missing,
     * unimplemented, or (mingw) declared without a linkable symbol, the CPU
     * clock stays as the fallback. */
#if defined(CLOCK_MONOTONIC) && !defined(_WIN32)
    {
        struct timespec ts;
        if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
            return (unsigned long long)ts.tv_sec * 1000ULL +
                   (unsigned long long)(ts.tv_nsec / 1000000L);
    }
#endif
    return (unsigned long long)((double)clock() * 1000.0 / (double)CLOCKS_PER_SEC);
}

/* The current renderer: stashed inside the Duktape context so every native
 * function can find it without globals. */
static void js_stash_renderer(duk_context *ctx, CwvRenderer *r) {
    duk_push_global_stash(ctx);
    duk_push_pointer(ctx, (void *)r);
    duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("renderer"));
    duk_pop(ctx);
}

static CwvRenderer *js_get_renderer(duk_context *ctx) {
    CwvRenderer *r = NULL;
    duk_push_global_stash(ctx);
    duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("renderer"));
    r = (CwvRenderer *)duk_get_pointer(ctx, -1);
    duk_pop_2(ctx);
    return r;
}

/* --------------------------------------------------------------------------
 * console ring buffer
 * ------------------------------------------------------------------------ */

/* Append one line to the console buffer.  (duk_... arguments are stringified
 * by the console methods themselves before calling this.) */
static void js_console_add(CwvJs *js, const char *level, const char *msg) {
    int slot;
    char line[VW_CONSOLE_LINE];
    if (!js) return;
    cwv_log_console(level, msg);   /* (122) same funnel as the on-screen console */
    /* build the full line first so repeat detection compares identically
     * formatted text (level prefix included) */
    snprintf(line, VW_CONSOLE_LINE, "%.8s: %.240s", level, msg);
    /* (108) CWV_CONSOLE_STREAM=1 mirrors the page console to stderr as it is
     * written.  The in-page console is a ring buffer, so a loading screen
     * evicts exactly the early lines you need when diagnosing a stall. */
    {
        static int stream_checked = 0, stream_on = 0;
        if (!stream_checked) {
            const char *v = getenv("CWV_CONSOLE_STREAM");
            stream_on = (v && v[0] == '1');
            stream_checked = 1;
        }
        if (stream_on) fprintf(stderr, "[js] %s\n", line);
    }
    /* same line twice in a row -> count it, don't store it again */
    if (js->console_count > 0) {
        int last = js->console_count - 1;
        if (js->console_count <= VW_MAX_CONSOLE_LINES &&
            strcmp(js->console[last], line) == 0) {
            if (js->console_repeats[last] < 255) js->console_repeats[last]++;
            return;
        }
    }
    if (level[0] == 'e' && !strncmp(level, "error", 5)) js->console_errors++;
    else if (level[0] == 'w' && !strncmp(level, "warn", 4)) js->console_warns++;
    slot = js->console_count;
    if (slot >= VW_MAX_CONSOLE_LINES) {
        /* buffer full: drop the oldest line (a simple ring) */
        memmove(js->console[0], js->console[1],
                (VW_MAX_CONSOLE_LINES - 1) * VW_CONSOLE_LINE);
        memmove(js->console_repeats, js->console_repeats + 1,
                (VW_MAX_CONSOLE_LINES - 1));
        js->console_repeats[VW_MAX_CONSOLE_LINES - 1] = 0;
        slot = VW_MAX_CONSOLE_LINES - 1;
    }
    /* "%.240s" caps the message so the line can never exceed 256 bytes. */
    snprintf(js->console[slot], VW_CONSOLE_LINE, "%.8s: %.240s", level, msg);
    js->console_repeats[slot] = 1;
    js->console_count = slot + 1;
}

/* Public: add a line from the C side (image loader diagnostics). */
void js_console_add_line(CwvRenderer *r, const char *level, const char *msg) {
    if (!r || !r->js || !level || !msg) return;
    js_console_add(r->js, level, msg);   /* js_console_add writes the log */
}

/* Format the whole console into `out` (for the test harness / debugging). */
int js_console_dump(const CwvRenderer *r, char *out, size_t cap) {
    int i, n = 0;
    if (!r || !r->js) { snprintf(out, cap, "(no js context)\n"); return 0; }
    for (i = 0; i < r->js->console_count; i++) {
        n += snprintf(out + n, cap > (size_t)n ? cap - n : 0, "%s\n",
                      r->js->console[i]);
        if (r->js->console_repeats[i] > 1)
            n += snprintf(out + n, cap > (size_t)n ? cap - n : 0,
                          "  [x%u]\n", (unsigned)r->js->console_repeats[i]);
    }
    if (n == 0) snprintf(out, cap, "(console empty)\n");
    return r->js->console_count;
}

/* Totals for the debug overlay: how many error/warn lines and how many
 * ring entries (including repeats collapsed into their first occurrence). */
void js_console_stats(const CwvRenderer *r, int *errors, int *warns,
                      int *lines) {
    if (!r || !r->js) {
        if (errors) *errors = 0;
        if (warns) *warns = 0;
        if (lines) *lines = 0;
        return;
    }
    if (errors) *errors = r->js->console_errors;
    if (warns) *warns = r->js->console_warns;
    if (lines) *lines = r->js->console_count;
}

/* The most recent "error: ..." console line ("" when none) - for the
 * DevTools console's "Last error" row.  The pointer is valid until the next
 * console write; copy it if you keep it. */
const char *js_console_last_error(const CwvRenderer *r) {
    int i;
    if (!r || !r->js) return "";
    for (i = r->js->console_count - 1; i >= 0; i--)
        if (!strncmp(r->js->console[i], "error:", 6)) return r->js->console[i];
    return "";
}

/* Common console.* implementation: stringify every argument, space-joined. */
static duk_ret_t js_console_generic(duk_context *ctx, const char *level) {
    CwvRenderer *r = js_get_renderer(ctx);
    char line[VW_CONSOLE_LINE];
    int nargs = duk_get_top(ctx), i, n = 0;
    for (i = 0; i < nargs; i++) {
        const char *s = duk_safe_to_string(ctx, i);
        n += snprintf(line + n, sizeof(line) - (size_t)n, "%s%s",
                      i ? " " : "", s);
        if ((size_t)n >= sizeof(line)) break;
    }
    if (r && r->js) js_console_add(r->js, level, line);
    return 0;
}

static duk_ret_t js_console_log(duk_context *ctx)   { return js_console_generic(ctx, "log"); }
static duk_ret_t js_console_info(duk_context *ctx)  { return js_console_generic(ctx, "info"); }
static duk_ret_t js_console_warn(duk_context *ctx)  { return js_console_generic(ctx, "warn"); }
static duk_ret_t js_console_error(duk_context *ctx) { return js_console_generic(ctx, "error"); }

/* --------------------------------------------------------------------------
 * element objects
 * ------------------------------------------------------------------------ */

/* Wrap a node index as a JS element object.  The object is a plain JS object
 * carrying a hidden "idx" property; its prototype (built once at init from
 * JS_ELEMENT_METHODS[]) provides all the element methods, so elements are
 * cheap to create and garbage-collect like any other JS object. */
/* (110) Constructor stub for the HTML*Element globals: instances are never
 * built from JS, the name only has to exist for instanceof and typeof. */
static duk_ret_t js_element_ctor_stub(duk_context *ctx) {
    duk_push_this(ctx);
    return 1;
}

static void js_push_element(duk_context *ctx, int node_index) {
    if (node_index < 0) {
        duk_push_null(ctx);
        return;
    }
    /* (110) ONE wrapper per node, cached in __vw_elems.
     *
     * Wrappers used to be rebuilt on every lookup, so `img.onload = fn` set a
     * property on a throwaway object: the handler was gone by the time the
     * load completed, and the game's asset counter never moved.  In a browser
     * an element IS one object for its whole life, and code relies on it. */
    duk_get_global_string(ctx, "__vw_elems");
    if (duk_is_array(ctx, -1)) {
        duk_get_prop_index(ctx, -1, (duk_uarridx_t)node_index);
        if (duk_is_object(ctx, -1)) {
            duk_remove(ctx, -2);              /* [cached] */
            return;
        }
        duk_pop(ctx);                          /* [arr] */
        {
            duk_push_object(ctx);              /* [arr, obj] */
            duk_push_int(ctx, node_index);
            duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("idx"));
            duk_push_global_stash(ctx);
            duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("element_proto"));
            duk_remove(ctx, -2);               /* [arr, obj, proto] */
            duk_set_prototype(ctx, -2);        /* [arr, obj] */
            duk_dup(ctx, -1);
            duk_put_prop_index(ctx, -3, (duk_uarridx_t)node_index);
            duk_remove(ctx, -2);               /* [obj] */
        }
        return;
    }
    duk_pop(ctx);
    /* Build the wrapper FIRST so it sits below the prototype on the stack.
       duk_set_prototype(idx) takes the prototype from the STACK TOP and
       applies it to the value at `idx`, popping the prototype - so the
       stack must be [wrapper, proto] here, never [proto, wrapper].
       (The old order handed the shared element_proto object to JS: every
       getElementById returned the same object, and its hidden "idx" was
       read through the prototype chain from whichever wrapper happened
       to be created last - elements "worked" only when they were the
       last lookup.) */
    duk_push_object(ctx);                 /* -> [obj] */
    duk_push_int(ctx, node_index);
    duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("idx"));  /* obj.idx */
    duk_push_global_stash(ctx);
    duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("element_proto"));
    duk_remove(ctx, -2);                 /* stash obj no longer needed */
    duk_set_prototype(ctx, -2);           /* obj.__proto__ = element_proto
                                             (pops proto; -> [obj]) */
}

/* The node index hidden inside an element object, or -1. */
static int js_this_element(duk_context *ctx) {
    duk_push_this(ctx);
    duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("idx"));
    int idx = duk_get_int_default(ctx, -1, -1);
    duk_pop_2(ctx);
    return idx;
}

/* The node index hidden inside the element passed as argument `arg`, or -1. */
static int js_this_element_arg(duk_context *ctx, int arg) {
    int idx = -1;
    duk_dup(ctx, arg);
    if (duk_is_object(ctx, -1)) {
        duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("idx"));
        idx = duk_get_int_default(ctx, -1, -1);
        duk_pop(ctx);
    }
    duk_pop(ctx);
    return idx;
}

/* From a box node (an element), find the text-run node that visually owns its
 * content: the first following non-box node that has text, before the next
 * element box starts.  The flat node list has no parent pointers, so this is
 * a heuristic - but the parser emits children contiguously after the box,
 * which makes it reliable in practice.  Returns the element's own index when
 * no text child exists (text can then be painted on the box itself). */
static int js_text_owner(CwvRenderer *r, int node_index) {
    int i;
    if (node_index < 0 || node_index >= r->node_count) return -1;
    if (!r->nodes[node_index].is_box) return node_index;
    for (i = node_index + 1; i < r->node_count; i++) {
        CwvNode *n = &r->nodes[i];
        if (n->is_box) break;             /* a new element starts: stop */
        if (n->is_option) continue;       /* option labels are picker data */
        if (n->text[0]) return i;
    }
    return node_index;
}

/* setText / getText / setValue / getValue --------------------------------- */

static duk_ret_t js_el_set_text(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    const char *text = duk_to_string(ctx, 0);
    int owner;
    if (!r || idx < 0 || idx >= r->node_count) return 0;
    owner = js_text_owner(r, idx);
    if (owner < 0) owner = idx;
    snprintf(r->nodes[owner].text, sizeof(r->nodes[owner].text), "%s", text);
    return 0;
}

static duk_ret_t js_el_get_text(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx), owner;
    if (!r || idx < 0 || idx >= r->node_count) { duk_push_string(ctx, ""); return 1; }
    /* Chrome's textContent/value reads the element's text CONTENT, which
       lives in the child text node for box elements - the same owner the
       setter writes (js_el_set_text).  Reading nodes[idx].text directly
       returned "" for every <div>/<button>/<p>. */
    owner = js_text_owner(r, idx);
    if (owner < 0) owner = idx;
    duk_push_string(ctx, r->nodes[owner].text);
    return 1;
}

/* Same as setText/getText, named for form controls. */
static duk_ret_t js_el_set_value(duk_context *ctx) { return js_el_set_text(ctx); }
static duk_ret_t js_el_get_value(duk_context *ctx) { return js_el_get_text(ctx); }

/* setClass: change the class attribute and re-match the page's CSS rules. */
static duk_ret_t js_prop_class_get(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    if (!r || idx < 0 || idx >= r->node_count) { duk_push_string(ctx, ""); return 1; }
    duk_push_string(ctx, r->nodes[idx].cls);
    return 1;
}

static duk_ret_t js_prop_class_set(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    const char *cls = duk_to_string(ctx, 0);
    if (!r || idx < 0 || idx >= r->node_count) return 0;
    snprintf(r->nodes[idx].cls, sizeof(r->nodes[idx].cls), "%s", cls);
    apply_rules(r, &r->nodes[idx], r->nodes[idx].id, r->nodes[idx].cls,
                r->nodes[idx].vcm_active);
    return 0;
}

/* Element.matches() and closest() use the same selector matcher as CSS and
 * document.querySelector(All), including ancestor/sibling relationships. */
static duk_ret_t js_el_matches(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    const char *sel = duk_to_string(ctx, 0);
    duk_push_boolean(ctx, r && idx >= 0 && selector_matches_node(sel, r, idx, 0));
    return 1;
}

static duk_ret_t js_el_closest(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    const char *sel = duk_to_string(ctx, 0);
    if (!r || idx < 0) { duk_push_null(ctx); return 1; }
    while (idx >= 0) {
        if (selector_matches_node(sel, r, idx, 0)) { js_push_element(ctx, idx); return 1; }
        idx = selector_parent_index(r, idx);
    }
    duk_push_null(ctx);
    return 1;
}

/* addEventListener("click", fn): the standard activation listener.
 * Returns true when the listener was registered (false: wrong event name
 * or table full). */
typedef struct { const char *name; duk_c_function fn; } JsFn;
static void js_register(duk_context *ctx, const JsFn *table, size_t count);

/* --------------------------------------------------------------------------
 * Experimental Canvas 2D subset. The backing store is deliberately opt-in
 * and bounded; no fake context is returned when the package did not request
 * beta-enable-canvas. Rasterization is clipped to the backing store, paths are
 * capped, and curves/arcs are flattened into line segments for the first pass.
 * ------------------------------------------------------------------------ */
static int js_canvas_context_index(duk_context *ctx) {
    int idx;
    duk_push_this(ctx);
    duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("canvas_idx"));
    idx = duk_get_int_default(ctx, -1, -1);
    duk_pop_2(ctx);
    return idx;
}

static int js_canvas_ensure(CwvNode *n) {
    size_t count;
    if (!n || !n->is_canvas || n->canvas_width <= 0 || n->canvas_height <= 0) return 0;
    if (n->canvas_pixels) return 1;
    count = (size_t)n->canvas_width * (size_t)n->canvas_height;
    if (count > (size_t)1024 * 768 || count > ((size_t)-1) / 4u) return 0;
    n->canvas_pixels = (unsigned char *)calloc(count, 4u);
    if (!n->canvas_pixels) return 0;
    n->canvas_dirty = 1;
    return 1;
}

/* Convert a Canvas rectangle to a clipped integer backing-store region.
 * Validate before float-to-int conversion: script values can be NaN, infinity,
 * or finite magnitudes outside the range of int. */
static int js_canvas_rect_bounds(CwvNode *n, double dx, double dy,
                                double dw, double dh,
                                int *x0, int *y0, int *x1, int *y1) {
    double ex, ey, ax, ay, bx, by;
    if (!n || !x0 || !y0 || !x1 || !y1 ||
        !isfinite(dx) || !isfinite(dy) || !isfinite(dw) || !isfinite(dh) ||
        dw <= 0.0 || dh <= 0.0) return 0;
    ex = dx + dw;
    ey = dy + dh;
    if (dx >= n->canvas_width || dy >= n->canvas_height ||
        ex <= 0.0 || ey <= 0.0) return 0;
    ax = floor(dx); ay = floor(dy);
    bx = ceil(ex); by = ceil(ey);
    if (ax < 0.0) ax = 0.0;
    if (ay < 0.0) ay = 0.0;
    if (bx > n->canvas_width) bx = n->canvas_width;
    if (by > n->canvas_height) by = n->canvas_height;
    if (ax >= bx || ay >= by) return 0;
    /* All values are now bounded by the canvas dimensions. */
    *x0 = (int)ax; *y0 = (int)ay; *x1 = (int)bx; *y1 = (int)by;
    return 1;
}

/* (86) globalCompositeOperation.  Every drawing entry point calls
 * js_canvas_load_comp() first; the painter then blends with the requested
 * Porter-Duff / separable blend mode instead of always source-over. */
enum {
    CWV_COMP_SOURCE_OVER = 0, CWV_COMP_DEST_OUT, CWV_COMP_DEST_OVER,
    CWV_COMP_SRC_ATOP, CWV_COMP_SRC_IN, CWV_COMP_DEST_IN, CWV_COMP_XOR,
    CWV_COMP_LIGHTER, CWV_COMP_COPY, CWV_COMP_MULTIPLY, CWV_COMP_SCREEN,
    CWV_COMP_OVERLAY, CWV_COMP_DARKEN, CWV_COMP_LIGHTEN
};
static int js_canvas_comp = CWV_COMP_SOURCE_OVER;

static void js_canvas_load_comp(duk_context *ctx) {
    const char *op = NULL;
    js_canvas_comp = CWV_COMP_SOURCE_OVER;
    duk_push_this(ctx);
    duk_get_prop_string(ctx, -1, "globalCompositeOperation");
    if (duk_is_string(ctx, -1)) op = duk_get_string(ctx, -1);
    if (op) {
        if (!strcmp(op, "destination-out")) js_canvas_comp = CWV_COMP_DEST_OUT;
        else if (!strcmp(op, "destination-over")) js_canvas_comp = CWV_COMP_DEST_OVER;
        else if (!strcmp(op, "source-atop")) js_canvas_comp = CWV_COMP_SRC_ATOP;
        else if (!strcmp(op, "source-in")) js_canvas_comp = CWV_COMP_SRC_IN;
        else if (!strcmp(op, "destination-in")) js_canvas_comp = CWV_COMP_DEST_IN;
        else if (!strcmp(op, "xor")) js_canvas_comp = CWV_COMP_XOR;
        else if (!strcmp(op, "lighter")) js_canvas_comp = CWV_COMP_LIGHTER;
        else if (!strcmp(op, "copy")) js_canvas_comp = CWV_COMP_COPY;
        else if (!strcmp(op, "multiply")) js_canvas_comp = CWV_COMP_MULTIPLY;
        else if (!strcmp(op, "screen")) js_canvas_comp = CWV_COMP_SCREEN;
        else if (!strcmp(op, "overlay")) js_canvas_comp = CWV_COMP_OVERLAY;
        else if (!strcmp(op, "darken")) js_canvas_comp = CWV_COMP_DARKEN;
        else if (!strcmp(op, "lighten")) js_canvas_comp = CWV_COMP_LIGHTEN;
    }
    duk_pop_2(ctx);
}

/* (86) shadows and filters: per-op approximations.  Offsets are exact;
 * blur is a bounded multi-pass spread (documented in SUPPORTED_METHODS), and
 * the CSS filter subset is applied per painted pixel. */
static int js_canvas_shadow_active = 0;
static unsigned js_canvas_shadow_color = 0;
static double js_canvas_shadow_dx = 0.0, js_canvas_shadow_dy = 0.0, js_canvas_shadow_blur = 0.0;
static int js_canvas_in_shadow_pass = 0;
enum { CWV_FILTER_NONE = 0, CWV_FILTER_GRAYSCALE, CWV_FILTER_SEPIA, CWV_FILTER_INVERT,
       CWV_FILTER_BRIGHTNESS, CWV_FILTER_CONTRAST, CWV_FILTER_SATURATE, CWV_FILTER_OPACITY };
static int js_canvas_filter_mode[4];
static double js_canvas_filter_amount[4];
static int js_canvas_filter_count = 0;

static void js_canvas_load_shadow(duk_context *ctx) {
    unsigned color;
    js_canvas_shadow_active = 0;
    js_canvas_shadow_dx = js_canvas_shadow_dy = js_canvas_shadow_blur = 0.0;
    duk_push_this(ctx);
    duk_get_prop_string(ctx, -1, "shadowColor");
    color = parse_color(duk_is_string(ctx, -1) ? duk_get_string(ctx, -1) : "rgba(0,0,0,0)",
                        rgba(0, 0, 0, 0));
    duk_pop(ctx);
    if (!(color & 0xff000000u)) { duk_pop(ctx); return; }
    duk_get_prop_string(ctx, -1, "shadowOffsetX");
    js_canvas_shadow_dx = duk_get_number_default(ctx, -1, 0.0); duk_pop(ctx);
    duk_get_prop_string(ctx, -1, "shadowOffsetY");
    js_canvas_shadow_dy = duk_get_number_default(ctx, -1, 0.0); duk_pop(ctx);
    duk_get_prop_string(ctx, -1, "shadowBlur");
    js_canvas_shadow_blur = duk_get_number_default(ctx, -1, 0.0); duk_pop(ctx);
    duk_pop(ctx);
    if (!isfinite(js_canvas_shadow_dx) || !isfinite(js_canvas_shadow_dy) ||
        !isfinite(js_canvas_shadow_blur)) return;
    if (js_canvas_shadow_blur < 0.0) js_canvas_shadow_blur = 0.0;
    if (js_canvas_shadow_blur > 32.0) js_canvas_shadow_blur = 32.0;
    js_canvas_shadow_color = color;
    js_canvas_shadow_active = 1;
}

static void js_canvas_load_filter(duk_context *ctx) {
    const char *f = NULL;
    js_canvas_filter_count = 0;
    duk_push_this(ctx);
    duk_get_prop_string(ctx, -1, "filter");
    if (duk_is_string(ctx, -1)) f = duk_get_string(ctx, -1);
    if (f && strcmp(f, "none") && *f) {
        const char *p = f;
        while (*p && js_canvas_filter_count < 4) {
            char name[32];
            size_t n = 0;
            int mode = CWV_FILTER_NONE;
            double amt = 1.0;
            while (*p == ' ') p++;
            while (*p && *p != '(' && *p != ' ' && n < sizeof(name) - 1)
                name[n++] = (char)tolower((unsigned char)*p++);
            name[n] = 0;
            if (!*name) break;
            if (*p == '(') {
                char *end = NULL;
                p++;
                amt = strtod(p, &end);
                while (end && *end == ' ') end++;
                if (end && *end == '%') amt /= 100.0;
                while (p && *p && *p != ')') p++;
                if (*p == ')') p++;
                while (*p == ' ') p++;
            }
            if (!strcmp(name, "grayscale")) mode = CWV_FILTER_GRAYSCALE;
            else if (!strcmp(name, "sepia")) mode = CWV_FILTER_SEPIA;
            else if (!strcmp(name, "invert")) mode = CWV_FILTER_INVERT;
            else if (!strcmp(name, "brightness")) mode = CWV_FILTER_BRIGHTNESS;
            else if (!strcmp(name, "contrast")) mode = CWV_FILTER_CONTRAST;
            else if (!strcmp(name, "saturate")) mode = CWV_FILTER_SATURATE;
            else if (!strcmp(name, "opacity")) mode = CWV_FILTER_OPACITY;
            else if (!strcmp(name, "blur")) mode = CWV_FILTER_NONE; /* spatial: approximated below */
            if (mode != CWV_FILTER_NONE) {
                js_canvas_filter_mode[js_canvas_filter_count] = mode;
                js_canvas_filter_amount[js_canvas_filter_count] = isfinite(amt) ? amt : 1.0;
                js_canvas_filter_count++;
            }
            if (*p == 0) break;
        }
    }
    duk_pop_2(ctx);
}

/* Apply the loaded filter chain to one source colour (0..255 each). */
static void js_canvas_apply_filters(unsigned *rr, unsigned *gg, unsigned *bb, double *aa) {
    int i;
    for (i = 0; i < js_canvas_filter_count; i++) {
        double r = *rr / 255.0, g = *gg / 255.0, b = *bb / 255.0;
        double a = js_canvas_filter_amount[i];
        switch (js_canvas_filter_mode[i]) {
        case CWV_FILTER_GRAYSCALE: {
            double l = 0.2126 * r + 0.7152 * g + 0.0722 * b;
            r += (l - r) * a; g += (l - g) * a; b += (l - b) * a;
            break;
        }
        case CWV_FILTER_SEPIA: {
            double sr = 0.393 * r + 0.769 * g + 0.189 * b;
            double sg = 0.349 * r + 0.686 * g + 0.168 * b;
            double sb = 0.272 * r + 0.534 * g + 0.131 * b;
            r += (sr - r) * a; g += (sg - g) * a; b += (sb - b) * a;
            break;
        }
        case CWV_FILTER_INVERT:
            r += ((1.0 - r) - r) * a; g += ((1.0 - g) - g) * a; b += ((1.0 - b) - b) * a;
            break;
        case CWV_FILTER_BRIGHTNESS:
            r *= a; g *= a; b *= a;
            break;
        case CWV_FILTER_CONTRAST:
            r = (r - 0.5) * a + 0.5; g = (g - 0.5) * a + 0.5; b = (b - 0.5) * a + 0.5;
            break;
        case CWV_FILTER_SATURATE: {
            double l = 0.2126 * r + 0.7152 * g + 0.0722 * b;
            r = l + (r - l) * a; g = l + (g - l) * a; b = l + (b - l) * a;
            break;
        }
        case CWV_FILTER_OPACITY:
            *aa *= a;
            break;
        default: break;
        }
        if (r < 0.0) r = 0.0;
        if (r > 1.0) r = 1.0;
        if (g < 0.0) g = 0.0;
        if (g > 1.0) g = 1.0;
        if (b < 0.0) b = 0.0;
        if (b > 1.0) b = 1.0;
        *rr = (unsigned)(r * 255.0 + 0.5);
        *gg = (unsigned)(g * 255.0 + 0.5);
        *bb = (unsigned)(b * 255.0 + 0.5);
    }
}

/* separable blend function: B(Cb, Cs) in 0..1 */
static double js_canvas_blend_channel(int mode, double cb, double cs) {
    switch (mode) {
        case CWV_COMP_MULTIPLY: return cb * cs;
        case CWV_COMP_SCREEN:   return cb + cs - cb * cs;
        case CWV_COMP_OVERLAY:  return cb <= 0.5 ? 2.0 * cb * cs
                                                 : 1.0 - 2.0 * (1.0 - cb) * (1.0 - cs);
        case CWV_COMP_DARKEN:   return cb < cs ? cb : cs;
        case CWV_COMP_LIGHTEN:  return cb > cs ? cb : cs;
        default:                return cs;
    }
}

static void js_canvas_paint_bounds(CwvNode *n, int x0, int y0, int x1, int y1,
                                   unsigned color, double alpha) {
    int x, y;
    unsigned sr, sg, sb;
    double sa;
    if (!n || !n->canvas_pixels || x0 >= x1 || y0 >= y1) return;
    if (alpha < 0.0) alpha = 0.0;
    if (alpha > 1.0) alpha = 1.0;
    sr = color & 255u;
    sg = (color >> 8) & 255u;
    sb = (color >> 16) & 255u;
    sa = alpha * ((color >> 24) & 255u) / 255.0;
    if (js_canvas_filter_count) js_canvas_apply_filters(&sr, &sg, &sb, &sa);
    if (js_canvas_shadow_active && !js_canvas_in_shadow_pass) {
        int pass, passes = js_canvas_shadow_blur > 0.5 ? 2 : 1;
        double shadow_alpha = ((js_canvas_shadow_color >> 24) & 255u) / 255.0;
        js_canvas_in_shadow_pass = 1;
        for (pass = 0; pass < passes; pass++) {
            double spread = js_canvas_shadow_blur > 0.5 ? (double)pass * (js_canvas_shadow_blur * 0.5) : 0.0;
            double a = alpha * shadow_alpha / (js_canvas_shadow_blur > 0.5 ? (double)passes : 1.0);
            js_canvas_paint_bounds(n,
                x0 + (int)floor(js_canvas_shadow_dx - spread),
                y0 + (int)floor(js_canvas_shadow_dy - spread),
                x1 + (int)ceil(js_canvas_shadow_dx + spread),
                y1 + (int)ceil(js_canvas_shadow_dy + spread),
                js_canvas_shadow_color, a);
        }
        js_canvas_in_shadow_pass = 0;
    }

    /* The common opaque case avoids per-pixel floating-point compositing.
       This matters for animated canvases that repaint large solid regions. */
    if (sa >= 1.0 && !n->canvas_clip_mask && js_canvas_comp == CWV_COMP_SOURCE_OVER) {
        for (y = y0; y < y1; y++) {
            unsigned char *p = n->canvas_pixels +
                ((size_t)y * n->canvas_width + x0) * 4u;
            for (x = x0; x < x1; x++, p += 4) {
                p[0] = (unsigned char)sr;
                p[1] = (unsigned char)sg;
                p[2] = (unsigned char)sb;
                p[3] = 255;
            }
        }
        return;
    }
    for (y = y0; y < y1; y++) for (x = x0; x < x1; x++) {
        size_t pixel_index = (size_t)y * n->canvas_width + (size_t)x;
        unsigned char *p;
        if (n->canvas_clip_mask && !n->canvas_clip_mask[pixel_index]) continue;
        p = n->canvas_pixels + pixel_index * 4u;
        {
            double da = p[3] / 255.0;
            double csr = sr / 255.0, csg = sg / 255.0, csb = sb / 255.0;
            double cbr = p[0] / 255.0, cbg = p[1] / 255.0, cbb = p[2] / 255.0;
            double oa = 0.0, cr = 0.0, cg = 0.0, cb = 0.0;
            switch (js_canvas_comp) {
            case CWV_COMP_DEST_OUT:
                oa = da * (1.0 - sa); cr = cbr; cg = cbg; cb = cbb; break;
            case CWV_COMP_DEST_OVER:
                oa = da + sa * (1.0 - da);
                cr = (cbr * da + csr * sa * (1.0 - da)) / (oa > 0.0 ? oa : 1.0);
                cg = (cbg * da + csg * sa * (1.0 - da)) / (oa > 0.0 ? oa : 1.0);
                cb = (cbb * da + csb * sa * (1.0 - da)) / (oa > 0.0 ? oa : 1.0);
                break;
            case CWV_COMP_SRC_ATOP:
                oa = da;
                cr = csr * sa + cbr * (1.0 - sa);
                cg = csg * sa + cbg * (1.0 - sa);
                cb = csb * sa + cbb * (1.0 - sa);
                break;
            case CWV_COMP_SRC_IN:  oa = sa * da; cr = csr; cg = csg; cb = csb; break;
            case CWV_COMP_DEST_IN: oa = sa * da; cr = cbr; cg = cbg; cb = cbb; break;
            case CWV_COMP_XOR:
                oa = sa * (1.0 - da) + da * (1.0 - sa);
                cr = (csr * sa * (1.0 - da) + cbr * da * (1.0 - sa)) / (oa > 0.0 ? oa : 1.0);
                cg = (csg * sa * (1.0 - da) + cbg * da * (1.0 - sa)) / (oa > 0.0 ? oa : 1.0);
                cb = (csb * sa * (1.0 - da) + cbb * da * (1.0 - sa)) / (oa > 0.0 ? oa : 1.0);
                break;
            case CWV_COMP_LIGHTER:
                oa = sa + da; if (oa > 1.0) oa = 1.0;
                cr = csr * sa + cbr * da; cg = csg * sa + cbg * da; cb = csb * sa + cbb * da;
                if (cr > oa) cr = oa;
                if (cg > oa) cg = oa;
                if (cb > oa) cb = oa;
                break;
            case CWV_COMP_COPY: oa = sa; cr = csr; cg = csg; cb = csb; break;
            case CWV_COMP_MULTIPLY: case CWV_COMP_SCREEN:
            case CWV_COMP_OVERLAY:  case CWV_COMP_DARKEN: case CWV_COMP_LIGHTEN: {
                double br = js_canvas_blend_channel(js_canvas_comp, cbr, csr);
                double bg = js_canvas_blend_channel(js_canvas_comp, cbg, csg);
                double bb = js_canvas_blend_channel(js_canvas_comp, cbb, csb);
                oa = sa + da * (1.0 - sa);
                cr = (csr * sa * (1.0 - da) + br * sa * da + cbr * da * (1.0 - sa)) / (oa > 0.0 ? oa : 1.0);
                cg = (csg * sa * (1.0 - da) + bg * sa * da + cbg * da * (1.0 - sa)) / (oa > 0.0 ? oa : 1.0);
                cb = (csb * sa * (1.0 - da) + bb * sa * da + cbb * da * (1.0 - sa)) / (oa > 0.0 ? oa : 1.0);
                break;
            }
            default: /* source-over */
                oa = sa + da * (1.0 - sa);
                cr = (csr * sa + cbr * da * (1.0 - sa)) / (oa > 0.0 ? oa : 1.0);
                cg = (csg * sa + cbg * da * (1.0 - sa)) / (oa > 0.0 ? oa : 1.0);
                cb = (csb * sa + cbb * da * (1.0 - sa)) / (oa > 0.0 ? oa : 1.0);
                break;
            }
            if (oa > 0.0) {
                p[0] = (unsigned char)(cr * 255.0 + 0.5);
                p[1] = (unsigned char)(cg * 255.0 + 0.5);
                p[2] = (unsigned char)(cb * 255.0 + 0.5);
                p[3] = (unsigned char)(oa * 255.0 + 0.5);
            } else {
                p[0] = p[1] = p[2] = p[3] = 0;
            }
        }
    }
}

static double js_canvas_context_alpha(duk_context *ctx) {
    double alpha = 1.0;
    duk_push_this(ctx); duk_get_prop_string(ctx, -1, "globalAlpha");
    if (duk_is_number(ctx, -1)) alpha = duk_get_number(ctx, -1);
    duk_pop_2(ctx);
    if (!isfinite(alpha)) alpha = 1.0;
    if (alpha < 0.0) alpha = 0.0;
    if (alpha > 1.0) alpha = 1.0;
    return alpha;
}

static unsigned js_canvas_context_style_color_at(duk_context *ctx, const char *property, double x, double y);
static void js_canvas_paint_style_span(duk_context *ctx, CwvNode *n, const char *property, int x0, int y, int x1, double alpha);

static unsigned js_canvas_context_color(duk_context *ctx, const char *property) {
    const char *style;
    unsigned color;
    duk_push_this(ctx); duk_get_prop_string(ctx, -1, property);
    style = duk_safe_to_string(ctx, -1);
    color = parse_color(style, rgba(0, 0, 0, 255));
    duk_pop_2(ctx);
    return color;
}


#define CWV_CANVAS_PATH_MAX 1024

/* Canvas transforms use the standard six-value affine matrix [a,b,c,d,e,f].
 * Matrix values live on the context object, not the canvas node, so each
 * context keeps independent state and save()/restore() can snapshot it. */
static void js_canvas_get_transform(duk_context *ctx, double m[6]) {
    int i;
    duk_push_this(ctx);
    duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("canvas_transform"));
    if (duk_is_array(ctx, -1) && duk_get_length(ctx, -1) == 6) {
        for (i = 0; i < 6; i++) {
            duk_get_prop_index(ctx, -1, (duk_uarridx_t)i);
            m[i] = duk_get_number_default(ctx, -1, i == 0 || i == 3 ? 1.0 : 0.0);
            duk_pop(ctx);
        }
    } else {
        m[0] = 1.0; m[1] = 0.0; m[2] = 0.0;
        m[3] = 1.0; m[4] = 0.0; m[5] = 0.0;
    }
    duk_pop_2(ctx);
}

static void js_canvas_set_transform(duk_context *ctx, const double m[6]) {
    int i;
    duk_push_this(ctx);
    duk_push_array(ctx);
    for (i = 0; i < 6; i++) {
        duk_push_number(ctx, m[i]);
        duk_put_prop_index(ctx, -2, (duk_uarridx_t)i);
    }
    duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("canvas_transform"));
    duk_pop(ctx);
}

static int js_canvas_transform_point(duk_context *ctx, double *x, double *y) {
    double m[6], px = *x, py = *y;
    js_canvas_get_transform(ctx, m);
    *x = m[0] * px + m[2] * py + m[4];
    *y = m[1] * px + m[3] * py + m[5];
    return isfinite(*x) && isfinite(*y) && fabs(*x) <= 1.0e9 && fabs(*y) <= 1.0e9;
}

static duk_ret_t js_canvas_translate(duk_context *ctx) {
    double m[6], x = duk_to_number(ctx, 0), y = duk_to_number(ctx, 1);
    if (!isfinite(x) || !isfinite(y)) return 0;
    js_canvas_get_transform(ctx, m);
    m[4] += m[0] * x + m[2] * y;
    m[5] += m[1] * x + m[3] * y;
    if (isfinite(m[4]) && isfinite(m[5])) js_canvas_set_transform(ctx, m);
    return 0;
}

static duk_ret_t js_canvas_scale(duk_context *ctx) {
    double m[6], x = duk_to_number(ctx, 0), y = duk_to_number(ctx, 1);
    if (!isfinite(x) || !isfinite(y)) return 0;
    js_canvas_get_transform(ctx, m);
    m[0] *= x; m[1] *= x; m[2] *= y; m[3] *= y;
    if (isfinite(m[0]) && isfinite(m[1]) && isfinite(m[2]) && isfinite(m[3]))
        js_canvas_set_transform(ctx, m);
    return 0;
}

static duk_ret_t js_canvas_rotate(duk_context *ctx) {
    double m[6], a = duk_to_number(ctx, 0), c, sn, a0, b0, c0, d0;
    if (!isfinite(a)) return 0;
    c = cos(a); sn = sin(a);
    js_canvas_get_transform(ctx, m);
    a0=m[0]; b0=m[1]; c0=m[2]; d0=m[3];
    m[0]=a0*c+c0*sn; m[1]=b0*c+d0*sn;
    m[2]=c0*c-a0*sn; m[3]=d0*c-b0*sn;
    if (isfinite(m[0]) && isfinite(m[1]) && isfinite(m[2]) && isfinite(m[3]))
        js_canvas_set_transform(ctx, m);
    return 0;
}

static duk_ret_t js_canvas_transform(duk_context *ctx) {
    double m[6], v[6], a,b,c,d,e,f;
    int i;
    for (i=0;i<6;i++) { v[i]=duk_to_number(ctx,i); if(!isfinite(v[i])) return 0; }
    js_canvas_get_transform(ctx,m);
    a=m[0]*v[0]+m[2]*v[1]; b=m[1]*v[0]+m[3]*v[1];
    c=m[0]*v[2]+m[2]*v[3]; d=m[1]*v[2]+m[3]*v[3];
    e=m[0]*v[4]+m[2]*v[5]+m[4]; f=m[1]*v[4]+m[3]*v[5]+m[5];
    m[0]=a;m[1]=b;m[2]=c;m[3]=d;m[4]=e;m[5]=f;
    for(i=0;i<6;i++) if(!isfinite(m[i])) return 0;
    js_canvas_set_transform(ctx,m);
    return 0;
}

/* (96) defined below with the DOMMatrix implementation */
static int  dom_matrix_read(duk_context *ctx, duk_idx_t idx, double m[6]);
static void dom_matrix_push(duk_context *ctx, const double m[6]);

static duk_ret_t js_canvas_set_transform_method(duk_context *ctx) {
    double m[6]; int i;
    if (duk_is_object(ctx, 0)) {
        /* (96) a DOMMatrix, a matrix-like object or a 6-element array */
        if (!dom_matrix_read(ctx, 0, m)) return 0;
    } else {
        for(i=0;i<6;i++) { m[i]=duk_to_number(ctx,i); if(!isfinite(m[i])) return 0; }
    }
    for(i=0;i<6;i++) if(!isfinite(m[i]) || fabs(m[i])>1.0e9) return 0;
    js_canvas_set_transform(ctx,m);
    return 0;
}

static duk_ret_t js_canvas_reset_transform(duk_context *ctx) {
    const double m[6] = {1.0,0.0,0.0,1.0,0.0,0.0};
    js_canvas_set_transform(ctx,m);
    return 0;
}

/* ---- DOMMatrix (96) -----------------------------------------------------
 * Chrome returns a DOMMatrix from getTransform() and accepts one in
 * setTransform()/transform().  Pages read a..f, the m11..m44 aliases, is2D,
 * isIdentity, and call multiply/translate/scale/rotate/invert/transformPoint.
 * This is the 2D subset: the 3D rows stay constant, exactly as a 2D context
 * reports them. */

static void dom_matrix_mult(const double a[6], const double b[6], double out[6]) {
    /* column-vector convention: out = a * b */
    out[0] = a[0] * b[0] + a[2] * b[1];
    out[1] = a[1] * b[0] + a[3] * b[1];
    out[2] = a[0] * b[2] + a[2] * b[3];
    out[3] = a[1] * b[2] + a[3] * b[3];
    out[4] = a[0] * b[4] + a[2] * b[5] + a[4];
    out[5] = a[1] * b[4] + a[3] * b[5] + a[5];
}

static int dom_matrix_read(duk_context *ctx, duk_idx_t idx, double m[6]) {
    static const char *keys[6] = {"a","b","c","d","e","f"};
    int i;
    if (duk_is_array(ctx, idx)) {
        if (duk_get_length(ctx, idx) < 6) return 0;
        for (i = 0; i < 6; i++) {
            duk_get_prop_index(ctx, idx, (duk_uarridx_t)i);
            m[i] = duk_get_number_default(ctx, -1, 0.0);
            duk_pop(ctx);
        }
        return 1;
    }
    if (!duk_is_object(ctx, idx)) return 0;
    for (i = 0; i < 6; i++) {
        duk_get_prop_string(ctx, idx, keys[i]);
        if (!duk_is_number(ctx, -1)) { duk_pop(ctx); return 0; }
        m[i] = duk_get_number(ctx, -1);
        duk_pop(ctx);
    }
    return 1;
}

/* write m back into the object at idx (a..f and the m11..m44 aliases) */
static void dom_matrix_write(duk_context *ctx, duk_idx_t idx, const double m[6]) {
    static const char *keys[6] = {"a","b","c","d","e","f"};
    double mm[16];
    int i;
    /* Negative indices would move as values are pushed below. */
    idx = duk_normalize_index(ctx, idx);
    if (idx < 0) return;
    for (i = 0; i < 16; i++) mm[i] = (i % 5 == 0) ? 1.0 : 0.0;
    mm[0] = m[0]; mm[1] = m[1]; mm[4] = m[2];
    mm[5] = m[3]; mm[12] = m[4]; mm[13] = m[5];
    for (i = 0; i < 6; i++) {
        duk_push_number(ctx, m[i]);
        duk_put_prop_string(ctx, idx, keys[i]);
    }
    for (i = 0; i < 16; i++) {
        char key[8];
        snprintf(key, sizeof(key), "m%d%d", i / 4 + 1, i % 4 + 1);
        duk_push_number(ctx, mm[i]);
        duk_put_prop_string(ctx, idx, key);
    }
    duk_push_boolean(ctx, 1); duk_put_prop_string(ctx, idx, "is2D");
    duk_push_boolean(ctx,
        m[0] == 1.0 && m[1] == 0.0 && m[2] == 0.0 &&
        m[3] == 1.0 && m[4] == 0.0 && m[5] == 0.0);
    duk_put_prop_string(ctx, idx, "isIdentity");
}

/* this-matrix methods: mutate in place and return this, like DOMMatrix */
static duk_ret_t js_dom_matrix_multiply(duk_context *ctx) {
    double a[6], b[6], out[6];
    duk_push_this(ctx);
    if (!dom_matrix_read(ctx, -1, a) || !dom_matrix_read(ctx, 0, b)) {
        duk_pop(ctx); duk_push_this(ctx); return 1;
    }
    dom_matrix_mult(a, b, out);
    dom_matrix_write(ctx, -1, out);
    duk_pop(ctx);
    duk_push_this(ctx);
    return 1;
}

static duk_ret_t js_dom_matrix_translate(duk_context *ctx) {
    double a[6], t[6] = {1,0,0,1,0,0}, out[6];
    t[4] = duk_get_number_default(ctx, 0, 0.0);
    t[5] = duk_get_number_default(ctx, 1, 0.0);
    duk_push_this(ctx);
    if (dom_matrix_read(ctx, -1, a)) {
        dom_matrix_mult(a, t, out);
        dom_matrix_write(ctx, -1, out);
    }
    duk_pop(ctx);
    duk_push_this(ctx);
    return 1;
}

static duk_ret_t js_dom_matrix_scale(duk_context *ctx) {
    double a[6], s[6] = {1,0,0,1,0,0}, out[6];
    s[0] = duk_get_number_default(ctx, 0, 1.0);
    s[3] = duk_get_number_default(ctx, 1, s[0]);
    duk_push_this(ctx);
    if (dom_matrix_read(ctx, -1, a)) {
        dom_matrix_mult(a, s, out);
        dom_matrix_write(ctx, -1, out);
    }
    duk_pop(ctx);
    duk_push_this(ctx);
    return 1;
}

static duk_ret_t js_dom_matrix_rotate(duk_context *ctx) {
    double a[6], r[6], out[6];
    double deg = duk_get_number_default(ctx, 0, 0.0) * 0.017453292519943295;
    r[0] = cos(deg); r[1] = sin(deg); r[2] = -sin(deg);
    r[3] = cos(deg); r[4] = 0.0; r[5] = 0.0;
    duk_push_this(ctx);
    if (dom_matrix_read(ctx, -1, a)) {
        dom_matrix_mult(a, r, out);
        dom_matrix_write(ctx, -1, out);
    }
    duk_pop(ctx);
    duk_push_this(ctx);
    return 1;
}

static duk_ret_t js_dom_matrix_invert(duk_context *ctx) {
    double a[6], inv[6], det;
    duk_push_this(ctx);
    if (dom_matrix_read(ctx, -1, a)) {
        det = a[0] * a[3] - a[1] * a[2];
        if (det != 0.0) {
            inv[0] =  a[3] / det;
            inv[1] = -a[1] / det;
            inv[2] = -a[2] / det;
            inv[3] =  a[0] / det;
            inv[4] = (a[2] * a[5] - a[3] * a[4]) / det;
            inv[5] = (a[1] * a[4] - a[0] * a[5]) / det;
            dom_matrix_write(ctx, -1, inv);
        }
    }
    duk_pop(ctx);
    duk_push_this(ctx);
    return 1;
}

static duk_ret_t js_dom_matrix_transform_point(duk_context *ctx) {
    double a[6], x, y;
    duk_push_this(ctx);
    if (!dom_matrix_read(ctx, -1, a)) { duk_pop(ctx); duk_push_object(ctx); return 1; }
    duk_pop(ctx);
    duk_get_prop_string(ctx, 0, "x");
    x = duk_get_number_default(ctx, -1, 0.0);
    duk_pop(ctx);
    duk_get_prop_string(ctx, 0, "y");
    y = duk_get_number_default(ctx, -1, 0.0);
    duk_pop(ctx);
    duk_push_object(ctx);
    duk_push_number(ctx, a[0] * x + a[2] * y + a[4]);
    duk_put_prop_string(ctx, -2, "x");
    duk_push_number(ctx, a[1] * x + a[3] * y + a[5]);
    duk_put_prop_string(ctx, -2, "y");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "z");
    duk_push_number(ctx, 1.0); duk_put_prop_string(ctx, -2, "w");
    return 1;
}

static duk_ret_t js_dom_matrix_to_string(duk_context *ctx) {
    double a[6];
    duk_push_this(ctx);
    if (!dom_matrix_read(ctx, -1, a)) { duk_pop(ctx); duk_push_string(ctx, "matrix(1, 0, 0, 1, 0, 0)"); return 1; }
    duk_pop(ctx);
    duk_push_sprintf(ctx, "matrix(%g, %g, %g, %g, %g, %g)",
                     a[0], a[1], a[2], a[3], a[4], a[5]);
    return 1;
}

/* Push a fresh prototype carrying the methods (cheap: matrices are not hot). */
static void dom_matrix_push_proto(duk_context *ctx) {
    duk_push_object(ctx);
    duk_push_c_function(ctx, js_dom_matrix_multiply, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "multiply");
    duk_push_c_function(ctx, js_dom_matrix_translate, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "translate");
    duk_push_c_function(ctx, js_dom_matrix_scale, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "scale");
    duk_push_c_function(ctx, js_dom_matrix_rotate, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "rotate");
    duk_push_c_function(ctx, js_dom_matrix_invert, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "invert");
    duk_push_c_function(ctx, js_dom_matrix_transform_point, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "transformPoint");
    duk_push_c_function(ctx, js_dom_matrix_to_string, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "toString");
}

static void dom_matrix_push(duk_context *ctx, const double m[6]) {
    duk_idx_t obj;
    duk_push_object(ctx);
    obj = duk_get_top_index(ctx);
    dom_matrix_write(ctx, obj, m);
    dom_matrix_push_proto(ctx);
    duk_set_prototype(ctx, obj);
}

/* new DOMMatrix() / new DOMMatrix([a,b,c,d,e,f]) / new DOMMatrix({a..f}) */
/* (96) navigator helpers: the app version comes from the port's
 * CWV_APP_VERSION define, and only the two touch-capable consoles report a
 * touch point (Wii U GamePad, PS Vita screen). */
static const char *js_ua_version(void) {
#ifdef CWV_APP_VERSION
    return CWV_APP_VERSION;
#else
    return "1.0";
#endif
}

static int js_platform_has_touch(void) {
    const char *name = cwv_platform_name();
    if (!name) return 0;
    if (strstr(name, "Wii U")) return 1;
    if (strstr(name, "Vita")) return 1;
    return 0;
}

static duk_ret_t js_navigator_java_enabled(duk_context *ctx) {
    (void)ctx;
    duk_push_false(ctx);
    return 1;
}

static duk_ret_t js_dom_matrix_ctor(duk_context *ctx) {
    double m[6] = {1,0,0,1,0,0};
    if (duk_get_top(ctx) >= 1) (void)dom_matrix_read(ctx, 0, m);
    dom_matrix_push(ctx, m);
    return 1;
}

static duk_ret_t js_canvas_get_transform_method(duk_context *ctx) {
    double m[6];
    js_canvas_get_transform(ctx, m);
    dom_matrix_push(ctx, m);      /* (96) a real DOMMatrix, like Chrome */
    return 1;
}

static int js_canvas_path_append(duk_context *ctx, CwvNode *n, double x, double y, int move, int already_transformed) {
    CwvCanvasPathPoint *next;
    int cap;
    if (!n || !isfinite(x) || !isfinite(y) || fabs(x) > 1.0e9 || fabs(y) > 1.0e9)
        return 0;
    if (!already_transformed && !js_canvas_transform_point(ctx, &x, &y)) return 0;
    if (n->canvas_path_count >= CWV_CANVAS_PATH_MAX) return 0;
    if (n->canvas_path_count >= n->canvas_path_capacity) {
        cap = n->canvas_path_capacity ? n->canvas_path_capacity * 2 : 32;
        if (cap > CWV_CANVAS_PATH_MAX) cap = CWV_CANVAS_PATH_MAX;
        next = (CwvCanvasPathPoint *)realloc(n->canvas_path, (size_t)cap * sizeof(*next));
        if (!next) return 0;
        n->canvas_path = next;
        n->canvas_path_capacity = cap;
    }
    n->canvas_path[n->canvas_path_count].x = x;
    n->canvas_path[n->canvas_path_count].y = y;
    n->canvas_path[n->canvas_path_count].move = move;
    n->canvas_path_count++;
    n->canvas_path_x = x; n->canvas_path_y = y;
    if (move) {
        n->canvas_path_start_x = x; n->canvas_path_start_y = y;
        n->canvas_path_has_current = 1;
    }
    return 1;
}

/* Temporary rectangle operations must preserve the actual path points as
 * well as the path cursor.  Saving only the count would let the temporary
 * rectangle overwrite the caller's first few points. */
static int js_canvas_path_save(CwvNode *n, CwvCanvasPathPoint **saved_points,
                               int *count, int *has_current,
                               double *x, double *y,
                               double *start_x, double *start_y) {
    *saved_points = NULL;
    *count = n->canvas_path_count;
    *has_current = n->canvas_path_has_current;
    *x = n->canvas_path_x; *y = n->canvas_path_y;
    *start_x = n->canvas_path_start_x; *start_y = n->canvas_path_start_y;
    if (*count > 0) {
        *saved_points = (CwvCanvasPathPoint *)malloc(
            (size_t)*count * sizeof(**saved_points));
        if (!*saved_points) return 0;
        memcpy(*saved_points, n->canvas_path,
               (size_t)*count * sizeof(**saved_points));
    }
    return 1;
}

static void js_canvas_path_restore(CwvNode *n,
                                   CwvCanvasPathPoint *saved_points,
                                   int count, int has_current,
                                   double x, double y,
                                   double start_x, double start_y) {
    if (count > 0 && saved_points)
        memcpy(n->canvas_path, saved_points,
               (size_t)count * sizeof(*saved_points));
    free(saved_points);
    n->canvas_path_count = count;
    n->canvas_path_has_current = has_current;
    n->canvas_path_x = x; n->canvas_path_y = y;
    n->canvas_path_start_x = start_x; n->canvas_path_start_y = start_y;
}

/* (114) Which canvas the drawing calls actually land on.  "The frame is
 * black" splits into two very different problems: nothing is drawn, or it is
 * drawn onto a canvas that is not the one on screen.  This records the target
 * of the most recent resolved drawing context so the second case is visible. */
int g_cwv_last_canvas_node = -1;
static int g_cwv_drawimage_warn = 0;   /* (114) first few misses only */
/* (114) Per-op counters: a screen made only of fills and clears is a very
 * different bug from one whose sprites are blitted but invisible. */
unsigned long g_cwv_ops_rect = 0, g_cwv_ops_image = 0, g_cwv_ops_text = 0,
              g_cwv_ops_fill = 0, g_cwv_ops_clear = 0;
/* (117) drawImage sources split by size: a full-frame composite is about the
 * viewport, a texture-page blit is much wider.  Telling them apart says whether
 * sprites are drawn into the surface at all. */
unsigned long g_cwv_img_surface = 0, g_cwv_img_page = 0;

static CwvNode *js_canvas_node(duk_context *ctx, CwvRenderer **renderer) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_canvas_context_index(ctx);
    if (renderer) *renderer = r;
    if (!r || idx < 0 || idx >= r->node_count || !r->nodes[idx].is_canvas ||
        !cwv_canvas_enabled() || !js_canvas_ensure(&r->nodes[idx])) return NULL;
    g_cwv_last_canvas_node = idx;
    return &r->nodes[idx];
}

static duk_ret_t js_canvas_begin_path(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    if (n) { n->canvas_path_count = 0; n->canvas_path_has_current = 0; }
    return 0;
}

static duk_ret_t js_canvas_move_to(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    double x = duk_to_number(ctx, 0), y = duk_to_number(ctx, 1);
    if (n) (void)js_canvas_path_append(ctx, n, x, y, 1, 0);
    return 0;
}

static duk_ret_t js_canvas_line_to(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    double x = duk_to_number(ctx, 0), y = duk_to_number(ctx, 1);
    if (!n) return 0;
    if (!n->canvas_path_has_current) (void)js_canvas_path_append(ctx, n, x, y, 1, 0);
    else (void)js_canvas_path_append(ctx, n, x, y, 0, 0);
    return 0;
}

static duk_ret_t js_canvas_close_path(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    if (n && n->canvas_path_has_current)
        (void)js_canvas_path_append(ctx, n, n->canvas_path_start_x, n->canvas_path_start_y, 0, 1);
    return 0;
}

/* Add a closed rectangle subpath. Negative dimensions reverse the direction,
 * matching the Canvas 2D rect() contract without allocating a separate path. */
static duk_ret_t js_canvas_rect(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    double x = duk_to_number(ctx, 0), y = duk_to_number(ctx, 1);
    double w = duk_to_number(ctx, 2), h = duk_to_number(ctx, 3);
    double x2, y2;
    if (!n || !isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h) ||
        fabs(x) > 1.0e9 || fabs(y) > 1.0e9 ||
        fabs(w) > 1.0e9 || fabs(h) > 1.0e9) return 0;
    x2 = x + w; y2 = y + h;
    if (!isfinite(x2) || !isfinite(y2) || fabs(x2) > 1.0e9 || fabs(y2) > 1.0e9)
        return 0;
    (void)js_canvas_path_append(ctx, n, x, y, 1, 0);
    (void)js_canvas_path_append(ctx, n, x2, y, 0, 0);
    (void)js_canvas_path_append(ctx, n, x2, y2, 0, 0);
    (void)js_canvas_path_append(ctx, n, x, y2, 0, 0);
    (void)js_canvas_path_append(ctx, n, x, y, 0, 0);
    return 0;
}

/* Save/restore covers the drawing-state properties implemented by CWV,
 * including the immutable clipping-mask buffer. */
static duk_ret_t js_canvas_save(duk_context *ctx) {
    duk_uarridx_t index;
    duk_push_this(ctx);
    duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("canvas_state_stack"));
    if (!duk_is_array(ctx, -1)) {
        duk_pop(ctx);
        duk_push_array(ctx);
        duk_dup(ctx, -1);
        duk_put_prop_string(ctx, -3, DUK_HIDDEN_SYMBOL("canvas_state_stack"));
    }
    index = (duk_uarridx_t)duk_get_length(ctx, -1);
    duk_push_object(ctx);
    duk_get_prop_string(ctx, -3, "fillStyle"); duk_put_prop_string(ctx, -2, "fillStyle");
    duk_get_prop_string(ctx, -3, "font"); duk_put_prop_string(ctx, -2, "font");
    duk_get_prop_string(ctx, -3, "textAlign"); duk_put_prop_string(ctx, -2, "textAlign");
    duk_get_prop_string(ctx, -3, "textBaseline"); duk_put_prop_string(ctx, -2, "textBaseline");
    duk_get_prop_string(ctx, -3, "strokeStyle"); duk_put_prop_string(ctx, -2, "strokeStyle");
    duk_get_prop_string(ctx, -3, "lineWidth"); duk_put_prop_string(ctx, -2, "lineWidth");
    duk_get_prop_string(ctx, -3, "lineCap"); duk_put_prop_string(ctx, -2, "lineCap");
    duk_get_prop_string(ctx, -3, "lineJoin"); duk_put_prop_string(ctx, -2, "lineJoin");
    duk_get_prop_string(ctx, -3, "miterLimit"); duk_put_prop_string(ctx, -2, "miterLimit");
    duk_get_prop_string(ctx, -3, "globalAlpha"); duk_put_prop_string(ctx, -2, "globalAlpha");
    duk_get_prop_string(ctx, -3, "lineDashOffset"); duk_put_prop_string(ctx, -2, "lineDashOffset");
    duk_get_prop_string(ctx, -3, DUK_HIDDEN_SYMBOL("canvas_line_dash"));
    if (duk_is_array(ctx, -1)) duk_put_prop_string(ctx, -2, "_lineDash"); else duk_pop(ctx);
    duk_get_prop_string(ctx, -3, DUK_HIDDEN_SYMBOL("canvas_transform"));
    if (duk_is_array(ctx, -1)) duk_put_prop_string(ctx, -2, "_transform");
    else duk_pop(ctx);
    duk_get_prop_string(ctx, -3, DUK_HIDDEN_SYMBOL("canvas_clip_mask"));
    if (duk_is_buffer(ctx, -1)) duk_put_prop_string(ctx, -2, "_clipMask");
    else duk_pop(ctx);
    duk_put_prop_index(ctx, -2, index);
    duk_pop_2(ctx);
    return 0;
}

static duk_ret_t js_canvas_restore(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    duk_uarridx_t index;
    duk_push_this(ctx);
    duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("canvas_state_stack"));
    if (!duk_is_array(ctx, -1)) { duk_pop_2(ctx); return 0; }
    if (duk_get_length(ctx, -1) == 0) { duk_pop_2(ctx); return 0; }
    index = (duk_uarridx_t)(duk_get_length(ctx, -1) - 1);
    duk_get_prop_index(ctx, -1, index);
    if (duk_is_object(ctx, -1)) {
        const char *properties[] = { "fillStyle", "strokeStyle", "lineWidth", "lineCap", "lineJoin", "miterLimit", "globalAlpha", "lineDashOffset", "font", "textAlign", "textBaseline" };
        size_t i;
        for (i = 0; i < sizeof(properties) / sizeof(properties[0]); i++) {
            duk_get_prop_string(ctx, -1, properties[i]);
            duk_put_prop_string(ctx, -4, properties[i]);
        }
        duk_get_prop_string(ctx, -1, "_transform");
        if (duk_is_array(ctx, -1)) duk_put_prop_string(ctx, -4, DUK_HIDDEN_SYMBOL("canvas_transform"));
        else duk_pop(ctx);
        duk_get_prop_string(ctx, -1, "_lineDash");
        if (duk_is_array(ctx, -1)) duk_put_prop_string(ctx, -4, DUK_HIDDEN_SYMBOL("canvas_line_dash"));
        else duk_pop(ctx);
        duk_get_prop_string(ctx, -1, "_clipMask");
        if (duk_is_buffer(ctx, -1)) {
            duk_size_t mask_size = 0;
            unsigned char *mask = (unsigned char *)duk_get_buffer_data(ctx, -1, &mask_size);
            duk_put_prop_string(ctx, -4, DUK_HIDDEN_SYMBOL("canvas_clip_mask"));
            if (n && mask_size == (duk_size_t)n->canvas_width * (duk_size_t)n->canvas_height)
                n->canvas_clip_mask = mask;
            else if (n) n->canvas_clip_mask = NULL;
        } else {
            duk_pop(ctx);
            duk_push_null(ctx);
            duk_put_prop_string(ctx, -4, DUK_HIDDEN_SYMBOL("canvas_clip_mask"));
            if (n) n->canvas_clip_mask = NULL;
        }
    }
    duk_pop(ctx);
    duk_del_prop_index(ctx, -1, index);
    /* Deleting an array slot alone leaves length unchanged; shrink it so
       the next nested restore reaches the previous saved state. */
    duk_set_length(ctx, -1, index);
    duk_pop_2(ctx);
    return 0;
}

static duk_ret_t js_canvas_quadratic_curve_to(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    double cx=duk_to_number(ctx,0), cy=duk_to_number(ctx,1);
    double x=duk_to_number(ctx,2), y=duk_to_number(ctx,3);
    double sx,sy,t;
    int i;
    if (!n || !isfinite(cx)||!isfinite(cy)||!isfinite(x)||!isfinite(y)) return 0;
    if (!js_canvas_transform_point(ctx,&cx,&cy) || !js_canvas_transform_point(ctx,&x,&y)) return 0;
    if (!n->canvas_path_has_current) (void)js_canvas_path_append(ctx,n,cx,cy,1,1);
    sx=n->canvas_path_x; sy=n->canvas_path_y;
    for(i=1;i<=16;i++) {
        double px,py; t=(double)i/16.0;
        px=(1-t)*(1-t)*sx+2*(1-t)*t*cx+t*t*x;
        py=(1-t)*(1-t)*sy+2*(1-t)*t*cy+t*t*y;
        if(!js_canvas_path_append(ctx,n,px,py,0,1)) break;
    }
    return 0;
}

static duk_ret_t js_canvas_bezier_curve_to(duk_context *ctx) {
    CwvNode *n=js_canvas_node(ctx,NULL);
    double c1x=duk_to_number(ctx,0),c1y=duk_to_number(ctx,1);
    double c2x=duk_to_number(ctx,2),c2y=duk_to_number(ctx,3);
    double x=duk_to_number(ctx,4),y=duk_to_number(ctx,5),sx,sy,t;
    int i;
    if(!n||!isfinite(c1x)||!isfinite(c1y)||!isfinite(c2x)||!isfinite(c2y)||!isfinite(x)||!isfinite(y)) return 0;
    if(!js_canvas_transform_point(ctx,&c1x,&c1y)||!js_canvas_transform_point(ctx,&c2x,&c2y)||
       !js_canvas_transform_point(ctx,&x,&y)) return 0;
    if(!n->canvas_path_has_current) (void)js_canvas_path_append(ctx,n,c1x,c1y,1,1);
    sx=n->canvas_path_x; sy=n->canvas_path_y;
    for(i=1;i<=24;i++) {
        double u,px,py; t=(double)i/24.0; u=1-t;
        px=u*u*u*sx+3*u*u*t*c1x+3*u*t*t*c2x+t*t*t*x;
        py=u*u*u*sy+3*u*u*t*c1y+3*u*t*t*c2y+t*t*t*y;
        if(!js_canvas_path_append(ctx,n,px,py,0,1)) break;
    }
    return 0;
}

/* Normalize arc direction without repeated +/-2pi loops. Apart from being
 * faster for large inputs, fmod() keeps hostile finite angles bounded. */
static int js_canvas_arc_delta(double start, double end, int ccw,
                               double *delta_out) {
    double delta = end - start;
    if (!isfinite(delta)) return 0;
    if (!ccw) {
        if (delta >= 2.0 * CWV_PI) delta = 2.0 * CWV_PI;
        else {
            delta = fmod(delta, 2.0 * CWV_PI);
            if (delta < 0.0) delta += 2.0 * CWV_PI;
        }
    } else {
        if (delta <= -2.0 * CWV_PI) delta = -2.0 * CWV_PI;
        else {
            delta = fmod(delta, 2.0 * CWV_PI);
            if (delta > 0.0) delta -= 2.0 * CWV_PI;
        }
    }
    *delta_out = delta;
    return 1;
}

static duk_ret_t js_canvas_arc(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    double cx=duk_to_number(ctx,0), cy=duk_to_number(ctx,1), radius=duk_to_number(ctx,2);
    double start=duk_to_number(ctx,3), end=duk_to_number(ctx,4), delta;
    int ccw=duk_to_boolean(ctx,5), steps, i;
    if (!n || !isfinite(cx)||!isfinite(cy)||!isfinite(radius)||!isfinite(start)||!isfinite(end)||radius<0.0||radius>1.0e6) return 0;
    if (!js_canvas_arc_delta(start, end, ccw, &delta)) return 0;
    steps=(int)ceil(fabs(delta)*radius/2.0); if (steps<8) steps=8; if (steps>128) steps=128;
    for (i=0;i<=steps;i++) {
        double a=start+delta*(double)i/steps, x=cx+cos(a)*radius, y=cy+sin(a)*radius;
        if (i==0) {
            if (!n->canvas_path_has_current) (void)js_canvas_path_append(ctx, n,x,y,1, 0);
            else (void)js_canvas_path_append(ctx, n,x,y,0, 0);
        } else if (!js_canvas_path_append(ctx, n,x,y,0, 0)) break;
    }
    return 0;
}

/* Add an elliptical arc using the same bounded line-segment path model as
 * arc(). Rotation is applied to each sampled point before it is appended. */
static duk_ret_t js_canvas_ellipse(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    double cx = duk_to_number(ctx, 0), cy = duk_to_number(ctx, 1);
    double rx = duk_to_number(ctx, 2), ry = duk_to_number(ctx, 3);
    double rotation = duk_to_number(ctx, 4);
    double start = duk_to_number(ctx, 5), end = duk_to_number(ctx, 6);
    double delta, cosine, sine, radius;
    int ccw = duk_to_boolean(ctx, 7), steps, i;

    if (!n || !isfinite(cx) || !isfinite(cy) || !isfinite(rx) ||
        !isfinite(ry) || !isfinite(rotation) || !isfinite(start) ||
        !isfinite(end) || rx < 0.0 || ry < 0.0 ||
        rx > 1.0e6 || ry > 1.0e6) return 0;

    if (!js_canvas_arc_delta(start, end, ccw, &delta)) return 0;

    radius = rx > ry ? rx : ry;
    steps = (int)ceil(fabs(delta) * radius / 2.0);
    if (steps < 8) steps = 8;
    if (steps > 128) steps = 128;
    cosine = cos(rotation);
    sine = sin(rotation);

    for (i = 0; i <= steps; i++) {
        double angle = start + delta * (double)i / (double)steps;
        double local_x = rx * cos(angle);
        double local_y = ry * sin(angle);
        double x = cx + local_x * cosine - local_y * sine;
        double y = cy + local_x * sine + local_y * cosine;

        if (i == 0) {
            if (!n->canvas_path_has_current)
                (void)js_canvas_path_append(ctx, n, x, y, 1, 0);
            else
                (void)js_canvas_path_append(ctx, n, x, y, 0, 0);
        } else if (!js_canvas_path_append(ctx, n, x, y, 0, 0)) {
            break;
        }
    }
    return 0;
}

static int js_canvas_path_subpath_end(CwvNode *n, int start) {
    int i;
    for (i=start+1;i<n->canvas_path_count;i++) if (n->canvas_path[i].move) return i;
    return n->canvas_path_count;
}


static void js_canvas_paint_circle(CwvNode *n, double cx, double cy,
                                   double radius, unsigned color, double alpha) {
    int x0, y0, x1, y1, x, y;
    if (!n || radius <= 0.0 || !isfinite(cx) || !isfinite(cy)) return;
    x0 = (int)floor(cx - radius); y0 = (int)floor(cy - radius);
    x1 = (int)ceil(cx + radius); y1 = (int)ceil(cy + radius);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= n->canvas_width) x1 = n->canvas_width - 1;
    if (y1 >= n->canvas_height) y1 = n->canvas_height - 1;
    for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) {
        double dx = x - cx, dy = y - cy;
        if (dx * dx + dy * dy <= radius * radius + 1.0e-9)
            js_canvas_paint_bounds(n, x, y, x + 1, y + 1, color, alpha);
    }
}

static void js_canvas_paint_triangle(CwvNode *n,
                                    double ax, double ay, double bx, double by,
                                    double cx, double cy, unsigned color, double alpha) {
    double area = (bx-ax)*(cy-ay) - (by-ay)*(cx-ax);
    int x0, y0, x1, y1, x, y;
    if (!n || fabs(area) < 1.0e-9) return;
    x0 = (int)floor(fmin(ax, fmin(bx, cx)));
    y0 = (int)floor(fmin(ay, fmin(by, cy)));
    x1 = (int)ceil(fmax(ax, fmax(bx, cx)));
    y1 = (int)ceil(fmax(ay, fmax(by, cy)));
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= n->canvas_width) x1 = n->canvas_width - 1;
    if (y1 >= n->canvas_height) y1 = n->canvas_height - 1;
    for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) {
        double px=x, py=y;
        double e1=(bx-ax)*(py-ay)-(by-ay)*(px-ax);
        double e2=(cx-bx)*(py-by)-(cy-by)*(px-bx);
        double e3=(ax-cx)*(py-cy)-(ay-cy)*(px-cx);
        if ((e1 >= -1.0e-8 && e2 >= -1.0e-8 && e3 >= -1.0e-8) ||
            (e1 <=  1.0e-8 && e2 <=  1.0e-8 && e3 <=  1.0e-8))
            js_canvas_paint_bounds(n, x, y, x + 1, y + 1, color, alpha);
    }
}

/* Rasterize a segment with the Canvas lineCap rule.  Integer pixel positions
 * are used consistently with the existing non-antialiased rasterizer. */
static void js_canvas_stroke_line(CwvNode *n, double ax, double ay, double bx, double by,
                                  unsigned color, double alpha, double width,
                                  int cap_start, int cap_end) {
    double dx=bx-ax, dy=by-ay, length2=dx*dx+dy*dy, length=sqrt(length2);
    double radius=width*0.5, extension=0.0;
    int x0, y0, x1, y1, x, y;
    if (length < 1.0e-9) {
        if (cap_start == 2 || cap_end == 2)
            js_canvas_paint_circle(n, ax, ay, radius, color, alpha);
        return;
    }
    if (cap_start == 1 || cap_end == 1) extension = radius;
    x0=(int)floor(fmin(ax,bx)-radius-extension-1.0);
    y0=(int)floor(fmin(ay,by)-radius-extension-1.0);
    x1=(int)ceil(fmax(ax,bx)+radius+extension+1.0);
    y1=(int)ceil(fmax(ay,by)+radius+extension+1.0);
    if (x0 < 0) x0=0;
    if (y0 < 0) y0=0;
    if (x1 >= n->canvas_width) x1=n->canvas_width-1;
    if (y1 >= n->canvas_height) y1=n->canvas_height-1;
    for (y=y0; y<=y1; y++) for (x=x0; x<=x1; x++) {
        double px=x-ax, py=y-ay;
        double t=(px*dx+py*dy)/length2;
        double qx, qy, distance2;
        if (t < 0.0) {
            if (cap_start == 0) continue;
            if (cap_start == 1) {
                if (t < -radius/length) continue;
                qx=px - t*dx; qy=py - t*dy;
            } else { qx=px; qy=py; }
        } else if (t > 1.0) {
            if (cap_end == 0) continue;
            if (cap_end == 1) {
                if (t > 1.0+radius/length) continue;
                qx=px - (t-1.0)*dx; qy=py - (t-1.0)*dy;
            } else {
                qx=px-dx; qy=py-dy;
            }
        } else { qx=px-t*dx; qy=py-t*dy; }
        distance2=qx*qx+qy*qy;
        if (distance2 <= radius*radius+1.0e-9)
            js_canvas_paint_bounds(n,x,y,x+1,y+1,color,alpha);
    }
}

/* Fill the outside wedge at a connected pair of segments.  The miter is
 * bounded by miterLimit; an excessive miter falls back to a bevel. */
static void js_canvas_stroke_join(CwvNode *n, double ax, double ay,
                                  double vx, double vy, double bx, double by,
                                  double radius, int join, double miter_limit,
                                  unsigned color, double alpha) {
    double l1=hypot(vx-ax,vy-ay), l2=hypot(bx-vx,by-vy);
    double d1x,d1y,d2x,d2y,cross,side,n1x,n1y,n2x,n2y;
    double p1x,p1y,p2x,p2y, mx,my, denom, scale;
    if (l1 < 1.0e-9 || l2 < 1.0e-9) return;
    d1x=(vx-ax)/l1; d1y=(vy-ay)/l1;
    d2x=(bx-vx)/l2; d2y=(by-vy)/l2;
    cross=d1x*d2y-d1y*d2x;
    if (fabs(cross) < 1.0e-8) return;
    if (join == 2) { js_canvas_paint_circle(n,vx,vy,radius,color,alpha); return; }
    side = cross > 0.0 ? -1.0 : 1.0;
    n1x=-d1y*side; n1y=d1x*side;
    n2x=-d2y*side; n2y=d2x*side;
    p1x=vx+n1x*radius; p1y=vy+n1y*radius;
    p2x=vx+n2x*radius; p2y=vy+n2y*radius;
    if (join == 0) {
        js_canvas_paint_triangle(n,vx,vy,p1x,p1y,p2x,p2y,color,alpha);
        return;
    }
    denom=1.0+n1x*n2x+n1y*n2y;
    if (denom < 1.0e-8) {
        js_canvas_paint_triangle(n,vx,vy,p1x,p1y,p2x,p2y,color,alpha);
        return;
    }
    scale=radius*sqrt(2.0/denom);
    if (!isfinite(scale) || scale > radius*miter_limit) {
        js_canvas_paint_triangle(n,vx,vy,p1x,p1y,p2x,p2y,color,alpha);
        return;
    }
    mx=vx+(n1x+n2x)*(radius/denom);
    my=vy+(n1y+n2y)*(radius/denom);
    js_canvas_paint_triangle(n,p1x,p1y,mx,my,p2x,p2y,color,alpha);
}

static duk_ret_t js_canvas_set_line_dash(duk_context *ctx) {
    duk_uarridx_t i, count;
    double total = 0.0;
    if (!duk_is_array(ctx, 0)) return 0;
    count = (duk_uarridx_t)duk_get_length(ctx, 0);
    if (count > 32) return 0;
    for (i=0;i<count;i++) {
        double v;
        duk_get_prop_index(ctx,0,i); v=duk_to_number(ctx,-1); duk_pop(ctx);
        if (!isfinite(v) || v < 0.0) return 0;
        total += v;
    }
    if (!isfinite(total) || total > 1.0e6) return 0;
    duk_push_this(ctx);
    duk_push_array(ctx);
    for (i=0;i<count;i++) {
        duk_get_prop_index(ctx,0,i);
        duk_put_prop_index(ctx,-2,i);
    }
    duk_put_prop_string(ctx,-2,DUK_HIDDEN_SYMBOL("canvas_line_dash"));
    duk_pop(ctx);
    return 0;
}

static duk_ret_t js_canvas_get_line_dash(duk_context *ctx) {
    duk_push_this(ctx);
    duk_get_prop_string(ctx,-1,DUK_HIDDEN_SYMBOL("canvas_line_dash"));
    if (!duk_is_array(ctx,-1)) { duk_pop(ctx); duk_push_array(ctx); }
    duk_remove(ctx,-2);
    return 1;
}

static void js_canvas_stroke_dashed_line(CwvNode *n, double ax, double ay,
                                         double bx, double by, unsigned color,
                                         double alpha, double width,
                                         const double *dash, int dash_count,
                                         double offset, int cap) {
    double dx=bx-ax, dy=by-ay, length=sqrt(dx*dx+dy*dy);
    double total=0.0, position, remaining;
    int i, index=0, draw=1, guard=0;
    if (length <= 1.0e-9) {
        if (!dash_count) js_canvas_stroke_line(n,ax,ay,bx,by,color,alpha,width,cap,cap);
        return;
    }
    if (!dash_count) { js_canvas_stroke_line(n,ax,ay,bx,by,color,alpha,width,cap,cap); return; }
    for(i=0;i<dash_count;i++) total += dash[i];
    if (total <= 1.0e-9) { js_canvas_stroke_line(n,ax,ay,bx,by,color,alpha,width,cap,cap); return; }
    if (offset < 0.0) { offset = fmod(-offset,total); if (offset > 0.0) offset = total-offset; }
    else offset = fmod(offset,total);
    position=0.0;
    while (offset > 1.0e-9 && guard++ < dash_count*2) {
        remaining=dash[index];
        if (remaining <= 1.0e-9) { index=(index+1)%dash_count; draw=!draw; continue; }
        if (offset < remaining) { remaining-=offset; offset=0.0; break; }
        offset-=remaining; index=(index+1)%dash_count; draw=!draw;
    }
    remaining = dash[index] - offset;
    if (remaining <= 1.0e-9) { index=(index+1)%dash_count; draw=!draw; remaining=dash[index]; }
    guard=0;
    while (position < length && guard++ < 4096) {
        double step=remaining;
        double t0,t1;
        if (step <= 1.0e-9) { index=(index+1)%dash_count; draw=!draw; remaining=dash[index]; continue; }
        if (position+step > length) step=length-position;
        t0=position/length; t1=(position+step)/length;
        if (draw) js_canvas_stroke_line(n,ax+dx*t0,ay+dy*t0,ax+dx*t1,ay+dy*t1,color,alpha,width,cap,cap);
        position+=step; remaining-=step;
        if (remaining <= 1.0e-9) { index=(index+1)%dash_count; draw=!draw; remaining=dash[index]; }
    }
}

static duk_ret_t js_canvas_stroke(duk_context *ctx) {
    js_canvas_load_comp(ctx);
    js_canvas_load_shadow(ctx);
    js_canvas_load_filter(ctx);
    CwvNode *n=js_canvas_node(ctx,NULL); int i, end, dash_count=0;
    double width=1.0, dash[64], dash_offset=0.0, miter_limit=10.0;
    int cap=0, join=1;
    double alpha;
    if (!n || n->canvas_path_count<2) return 0;
    duk_push_this(ctx); duk_get_prop_string(ctx,-1,"lineWidth"); if(duk_is_number(ctx,-1))width=duk_get_number(ctx,-1); duk_pop(ctx);
    duk_get_prop_string(ctx,-1,"lineDashOffset"); if(duk_is_number(ctx,-1))dash_offset=duk_get_number(ctx,-1); duk_pop(ctx);
    duk_get_prop_string(ctx,-1,DUK_HIDDEN_SYMBOL("canvas_line_dash"));
    if (duk_is_array(ctx,-1)) {
        duk_uarridx_t di, dc=(duk_uarridx_t)duk_get_length(ctx,-1);
        if (dc <= 32) for(di=0;di<dc;di++) { duk_get_prop_index(ctx,-1,di); dash[dash_count++]=duk_get_number_default(ctx,-1,0.0); duk_pop(ctx); }
    }
    duk_pop(ctx); /* discard the dash array before reading context properties */
    duk_get_prop_string(ctx,-1,"lineCap");
    { const char *v=duk_safe_to_string(ctx,-1); if (!strcmp(v,"square")) cap=1; else if (!strcmp(v,"round")) cap=2; }
    duk_pop(ctx);
    duk_get_prop_string(ctx,-1,"lineJoin");
    { const char *v=duk_safe_to_string(ctx,-1); if (!strcmp(v,"bevel")) join=0; else if (!strcmp(v,"round")) join=2; }
    duk_pop(ctx);
    duk_get_prop_string(ctx,-1,"miterLimit");
    if (duk_is_number(ctx,-1)) miter_limit=duk_get_number(ctx,-1);
    duk_pop_2(ctx);
    if (!isfinite(miter_limit) || miter_limit < 1.0) miter_limit=10.0;
    if (dash_count & 1) { int di; for(di=0;di<dash_count;di++) dash[di+dash_count]=dash[di]; dash_count*=2; }
    if (!isfinite(dash_offset)) dash_offset=0.0;
    if (!isfinite(width) || width <= 0.0) return 0;
    if (width > 64.0) width = 64.0;
    alpha=js_canvas_context_alpha(ctx);
    for(i=0;i<n->canvas_path_count;) {
        double path_distance=0.0;
        end=js_canvas_path_subpath_end(n,i);
        {
        int closed = end - i >= 3 &&
            fabs(n->canvas_path[i].x-n->canvas_path[end-1].x) < 1.0e-9 &&
            fabs(n->canvas_path[i].y-n->canvas_path[end-1].y) < 1.0e-9;
        for(int j=i+1;j<end;j++) {
            double dx=n->canvas_path[j].x-n->canvas_path[j-1].x;
            double dy=n->canvas_path[j].y-n->canvas_path[j-1].y;
            unsigned segment_color = js_canvas_context_style_color_at(ctx,"strokeStyle",
                (n->canvas_path[j-1].x+n->canvas_path[j].x)*0.5,
                (n->canvas_path[j-1].y+n->canvas_path[j].y)*0.5);
            if (dash_count) {
                js_canvas_stroke_dashed_line(n,n->canvas_path[j-1].x,n->canvas_path[j-1].y,
                                             n->canvas_path[j].x,n->canvas_path[j].y,
                                             segment_color,alpha,width,dash,dash_count,
                                             dash_offset+path_distance,cap);
            } else {
                int first = !closed && (j == i + 1);
                int last = !closed && (j == end - 1);
                js_canvas_stroke_line(n,n->canvas_path[j-1].x,n->canvas_path[j-1].y,
                                      n->canvas_path[j].x,n->canvas_path[j].y,
                                      segment_color,alpha,width,first?cap:0,last?cap:0);
            }
            path_distance += sqrt(dx*dx+dy*dy);
        }
        if (!dash_count && end - i >= 3) {
            int first_vertex = closed ? i : i + 1;
            int last_vertex = end - 2;
            int v;
            for (v=first_vertex; v<=last_vertex; v++) {
                int prev = v - 1, next = v + 1;
                if (closed && v == i) prev = end - 2;
                if (closed && v == end - 1) continue;
                if (closed && v == i) next = i + 1;
                if (prev >= i && next < end)
                    js_canvas_stroke_join(n,n->canvas_path[prev].x,n->canvas_path[prev].y,
                                          n->canvas_path[v].x,n->canvas_path[v].y,
                                          n->canvas_path[next].x,n->canvas_path[next].y,
                                          width*0.5,join,miter_limit,
                                          js_canvas_context_style_color_at(ctx,"strokeStyle",
                                              n->canvas_path[v].x,n->canvas_path[v].y),alpha);
            }
        }
        }
        i=end;
    }
    n->canvas_dirty=1; return 0;
}

static int js_canvas_compare_double(const void *a, const void *b) {
    double da = *(const double *)a, db = *(const double *)b;
    return da < db ? -1 : da > db ? 1 : 0;
}

typedef struct {
    double x;
    int winding;
} CwvCanvasCrossing;

static int js_canvas_compare_crossing(const void *a, const void *b) {
    const CwvCanvasCrossing *ca = (const CwvCanvasCrossing *)a;
    const CwvCanvasCrossing *cb = (const CwvCanvasCrossing *)b;
    return ca->x < cb->x ? -1 : ca->x > cb->x ? 1 : 0;
}

/* Build a new clip mask from the current path and intersect it with the
 * previous clip. The mask is immutable after creation so save()/restore()
 * can retain buffer references instead of copying up to 768 KiB per save. */
static duk_ret_t js_canvas_clip(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    CwvCanvasCrossing crossings[CWV_CANVAS_PATH_MAX];
    const char *rule = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "nonzero";
    int even_odd = rule && strcmp(rule, "evenodd") == 0;
    int min_y, max_y, y, i;
    size_t mask_size;
    duk_size_t buffer_size = 0;
    unsigned char *mask;
    if (!n) return 0;
    mask_size = (size_t)n->canvas_width * (size_t)n->canvas_height;
    duk_push_fixed_buffer(ctx, (duk_size_t)mask_size);
    mask = (unsigned char *)duk_get_buffer_data(ctx, -1, &buffer_size);
    if (!mask || buffer_size != (duk_size_t)mask_size) { duk_pop(ctx); return 0; }
    memset(mask, 0, mask_size);
    min_y = n->canvas_height;
    max_y = 0;
    for (i = 0; i < n->canvas_path_count; i++) {
        double py = n->canvas_path[i].y;
        if (py < min_y) min_y = (int)floor(py);
        if (py > max_y) max_y = (int)ceil(py);
    }
    if (min_y < 0) min_y = 0;
    if (max_y > n->canvas_height) max_y = n->canvas_height;
    for (y = min_y; y < max_y; y++) {
        double scan = y + 0.5, previous_x = 0.0;
        int count = 0, winding = 0, parity = 0, have_previous = 0;
        for (i = 0; i < n->canvas_path_count;) {
            int end = js_canvas_path_subpath_end(n, i);
            if (end - i >= 2) {
                int j;
                for (j = i; j < end; j++) {
                    int k = (j + 1 < end) ? j + 1 : i;
                    double x1 = n->canvas_path[j].x, y1 = n->canvas_path[j].y;
                    double x2 = n->canvas_path[k].x, y2 = n->canvas_path[k].y;
                    int direction = 0;
                    if (y1 <= scan && y2 > scan) direction = 1;
                    else if (y2 <= scan && y1 > scan) direction = -1;
                    if (direction && count < CWV_CANVAS_PATH_MAX) {
                        crossings[count].x = x1 + (scan-y1)*(x2-x1)/(y2-y1);
                        crossings[count].winding = direction;
                        count++;
                    }
                }
            }
            i = end;
        }
        if (count < 2) continue;
        qsort(crossings, (size_t)count, sizeof(crossings[0]), js_canvas_compare_crossing);
        i = 0;
        while (i < count) {
            double current_x = crossings[i].x;
            int group_winding = 0, group_count = 0;
            int x0, x1, x;
            if (have_previous && (even_odd ? parity != 0 : winding != 0) && current_x > previous_x) {
                x0 = (int)ceil(previous_x - 0.5);
                x1 = (int)ceil(current_x - 0.5);
                if (x0 < 0) x0 = 0;
                if (x1 > n->canvas_width) x1 = n->canvas_width;
                for (x = x0; x < x1; x++) {
                    size_t at = (size_t)y * n->canvas_width + (size_t)x;
                    if (!n->canvas_clip_mask || n->canvas_clip_mask[at]) mask[at] = 1;
                }
            }
            while (i < count && fabs(crossings[i].x-current_x) < 1.0e-9) {
                group_winding += crossings[i].winding;
                group_count++;
                i++;
            }
            if (even_odd) parity ^= (group_count & 1);
            else winding += group_winding;
            previous_x = current_x;
            have_previous = 1;
        }
    }
    duk_push_this(ctx);
    duk_dup(ctx, -2);
    duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("canvas_clip_mask"));
    duk_pop(ctx);
    n->canvas_clip_mask = mask;
    n->canvas_dirty = 1;
    duk_pop(ctx);
    return 0;
}

/* CanvasGradient objects are ordinary rooted Duktape objects. Stops are
 * retained in insertion order and sampled in software while rasterizing the
 * canvas backing store, so every platform receives identical RGBA pixels. */
static duk_ret_t js_canvas_gradient_add_color_stop(duk_context *ctx) {
    double offset = duk_to_number(ctx, 0);
    const char *value = duk_safe_to_string(ctx, 1);
    unsigned color;
    duk_uarridx_t at;
    if (!isfinite(offset) || offset < 0.0 || offset > 1.0 || !value) {
        return DUK_RET_RANGE_ERROR;
    }
    color = parse_color(value, rgba(0, 0, 0, 255));
    duk_push_this(ctx);
    duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("stops"));
    if (!duk_is_array(ctx, -1)) { duk_pop_2(ctx); return 0; }
    at = (duk_uarridx_t)duk_get_length(ctx, -1);
    if (at >= 64) { duk_pop_2(ctx); return DUK_RET_RANGE_ERROR; }
    duk_push_object(ctx);
    duk_push_number(ctx, offset); duk_put_prop_string(ctx, -2, "offset");
    duk_push_uint(ctx, color); duk_put_prop_string(ctx, -2, "color");
    duk_put_prop_index(ctx, -2, at);
    duk_pop_2(ctx);
    return 0;
}

static unsigned js_canvas_gradient_color(duk_context *ctx, int style_index,
                                         double x, double y) {
    double x0, y0, x1, y1, t, dx, dy, den;
    double offsets[64]; unsigned colors[64]; int count = 0, i, j;
    unsigned result;
    style_index = duk_normalize_index(ctx, style_index);
    duk_get_prop_string(ctx, style_index, DUK_HIDDEN_SYMBOL("coords"));
    if (!duk_is_array(ctx, -1) ||
        (duk_get_length(ctx, -1) != 4 && duk_get_length(ctx, -1) != 6)) {
        duk_pop(ctx); return rgba(0, 0, 0, 255);
    }
    {
        duk_size_t coord_count = duk_get_length(ctx, -1);
        double r0 = 0.0, r1 = 0.0;
        duk_get_prop_index(ctx, -1, 0); x0 = duk_get_number_default(ctx, -1, 0); duk_pop(ctx);
        duk_get_prop_index(ctx, -1, 1); y0 = duk_get_number_default(ctx, -1, 0); duk_pop(ctx);
        if (coord_count == 4) {
            duk_get_prop_index(ctx, -1, 2); x1 = duk_get_number_default(ctx, -1, 0); duk_pop(ctx);
            duk_get_prop_index(ctx, -1, 3); y1 = duk_get_number_default(ctx, -1, 0); duk_pop(ctx);
            dx = x1 - x0; dy = y1 - y0; den = dx * dx + dy * dy;
            t = den > 1.0e-12 ? ((x-x0)*dx + (y-y0)*dy) / den : 0.0;
        } else {
            double qx, qy, dr, aa, bb, cc, disc;
            duk_get_prop_index(ctx, -1, 2); r0 = duk_get_number_default(ctx, -1, 0); duk_pop(ctx);
            duk_get_prop_index(ctx, -1, 3); x1 = duk_get_number_default(ctx, -1, 0); duk_pop(ctx);
            duk_get_prop_index(ctx, -1, 4); y1 = duk_get_number_default(ctx, -1, 0); duk_pop(ctx);
            duk_get_prop_index(ctx, -1, 5); r1 = duk_get_number_default(ctx, -1, 0); duk_pop(ctx);
            qx = x - x0; qy = y - y0; dx = x1 - x0; dy = y1 - y0; dr = r1-r0;
            aa = dx*dx + dy*dy - dr*dr;
            bb = -2.0 * (qx*dx + qy*dy + r0*dr);
            cc = qx*qx + qy*qy - r0*r0;
            if (fabs(aa) < 1.0e-12) t = fabs(bb) > 1.0e-12 ? -cc/bb : 0.0;
            else {
                disc = bb*bb - 4.0*aa*cc;
                if (disc < 0.0) t = 0.0;
                else {
                    double root = sqrt(disc);
                    double ta = (-bb-root)/(2.0*aa), tb = (-bb+root)/(2.0*aa);
                    t = ta > tb ? ta : tb;
                }
            }
        }
    }
    duk_pop(ctx);
    if (!isfinite(t)) t = 0.0;
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    duk_get_prop_string(ctx, style_index, DUK_HIDDEN_SYMBOL("stops"));
    if (duk_is_array(ctx, -1)) {
        duk_uarridx_t n = duk_get_length(ctx, -1);
        for (i = 0; i < (int)n && i < 64; i++) {
            duk_get_prop_index(ctx, -1, (duk_uarridx_t)i);
            duk_get_prop_string(ctx, -1, "offset"); offsets[count] = duk_get_number_default(ctx, -1, 0); duk_pop(ctx);
            duk_get_prop_string(ctx, -1, "color"); colors[count] = duk_get_uint_default(ctx, -1, 0); duk_pop_2(ctx);
            count++;
        }
    }
    duk_pop(ctx);
    if (!count) return rgba(0, 0, 0, 255);
    for (i = 1; i < count; i++) {
        double o = offsets[i]; unsigned c = colors[i];
        for (j = i; j > 0 && offsets[j-1] > o; j--) { offsets[j] = offsets[j-1]; colors[j] = colors[j-1]; }
        offsets[j] = o; colors[j] = c;
    }
    if (t <= offsets[0]) return colors[0];
    if (t >= offsets[count-1]) return colors[count-1];
    for (i = 1; i < count; i++) if (t <= offsets[i]) {
        double span = offsets[i] - offsets[i-1];
        double f = span > 1.0e-12 ? (t-offsets[i-1])/span : 1.0;
        unsigned a = colors[i-1], b = colors[i];
        unsigned r = (unsigned)(((a&255u)*(1-f) + (b&255u)*f) + 0.5);
        unsigned g = (unsigned)((((a>>8)&255u)*(1-f) + ((b>>8)&255u)*f) + 0.5);
        unsigned bl = (unsigned)((((a>>16)&255u)*(1-f) + ((b>>16)&255u)*f) + 0.5);
        unsigned al = (unsigned)((((a>>24)&255u)*(1-f) + ((b>>24)&255u)*f) + 0.5);
        result = r | (g<<8) | (bl<<16) | (al<<24); return result;
    }
    return colors[count-1];
}

static unsigned js_canvas_pattern_color(duk_context *ctx, int pattern_index,
                                         double x, double y) {
    int width, height, ix, iy;
    char repetition[16] = "repeat";
    duk_size_t data_size = 0;
    unsigned char *data;
    unsigned color = 0;
    pattern_index = duk_normalize_index(ctx, pattern_index);
    duk_get_prop_string(ctx, pattern_index, "width");
    width = duk_get_int_default(ctx, -1, 0); duk_pop(ctx);
    duk_get_prop_string(ctx, pattern_index, "height");
    height = duk_get_int_default(ctx, -1, 0); duk_pop(ctx);
    duk_get_prop_string(ctx, pattern_index, "repetition");
    if (duk_is_string(ctx, -1))
        snprintf(repetition, sizeof(repetition), "%s", duk_get_string(ctx, -1));
    duk_pop(ctx);
    if (width <= 0 || height <= 0) return 0;
    ix = (int)floor(x); iy = (int)floor(y);
    if (!strcmp(repetition, "repeat") || !strcmp(repetition, "repeat-x")) {
        ix %= width; if (ix < 0) ix += width;
    } else if (ix < 0 || ix >= width) return 0;
    if (!strcmp(repetition, "repeat") || !strcmp(repetition, "repeat-y")) {
        iy %= height; if (iy < 0) iy += height;
    } else if (iy < 0 || iy >= height) return 0;
    duk_get_prop_string(ctx, pattern_index, DUK_HIDDEN_SYMBOL("data"));
    data = (unsigned char *)duk_get_buffer_data(ctx, -1, &data_size);
    if (data && data_size >= (duk_size_t)width * (duk_size_t)height * 4u) {
        const unsigned char *pixel = data + 4u * ((size_t)iy * (size_t)width + (size_t)ix);
        color = (unsigned)pixel[0] | ((unsigned)pixel[1] << 8) |
                ((unsigned)pixel[2] << 16) | ((unsigned)pixel[3] << 24);
    }
    duk_pop(ctx);
    return color;
}

static unsigned js_canvas_context_style_color_at(duk_context *ctx,
                                                   const char *property,
                                                   double x, double y) {
    unsigned color = rgba(0,0,0,255);
    duk_push_this(ctx); duk_get_prop_string(ctx,-1,property);
    if (duk_is_object(ctx,-1)) {
        int is_pattern = 0;
        duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("kind"));
        if (duk_is_string(ctx, -1))
            is_pattern = !strcmp(duk_get_string(ctx, -1), "pattern");
        duk_pop(ctx);
        if (is_pattern) color = js_canvas_pattern_color(ctx, -1, x, y);
        else color = js_canvas_gradient_color(ctx, -1, x, y);
    } else color=parse_color(duk_safe_to_string(ctx,-1),color);
    duk_pop_2(ctx);
    return color;
}

static void js_canvas_paint_style_span(duk_context *ctx, CwvNode *n,
                                       const char *property, int x0, int y,
                                       int x1, double alpha) {
    int x, per_pixel = 0;
    duk_push_this(ctx); duk_get_prop_string(ctx, -1, property);
    if (duk_is_object(ctx, -1)) {
        duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("kind"));
        per_pixel = duk_is_string(ctx, -1) &&
                    (!strcmp(duk_get_string(ctx, -1), "linear") ||
                     !strcmp(duk_get_string(ctx, -1), "radial") ||
                     !strcmp(duk_get_string(ctx, -1), "pattern"));
        duk_pop(ctx);
    }
    if (per_pixel) {
        for (x = x0; x < x1; x++) {
            unsigned c = js_canvas_context_style_color_at(ctx, property,
                                                           x + 0.5, y + 0.5);
            js_canvas_paint_bounds(n, x, y, x+1, y+1, c, alpha);
        }
    } else {
        unsigned c = duk_is_string(ctx, -1)
            ? parse_color(duk_get_string(ctx, -1), rgba(0,0,0,255))
            : rgba(0,0,0,255);
        js_canvas_paint_bounds(n, x0, y, x1, y+1, c, alpha);
    }
    duk_pop_2(ctx);
}

static int js_canvas_font_scale(duk_context *ctx) {
    const char *font; char *end; double size = 8.0;
    duk_push_this(ctx); duk_get_prop_string(ctx, -1, "font");
    font = duk_is_string(ctx, -1) ? duk_get_string(ctx, -1) : NULL;
    if (font) {
        const char *px = strstr(font, "px");
        const char *start = px ? px : font;
        while (start > font && ((start[-1] >= '0' && start[-1] <= '9') || start[-1] == '.')) start--;
        while (*start == ' ' || *start == '\t') start++;
        size = strtod(start, &end);
        if (end == start || !isfinite(size) || size <= 0.0) size = 8.0;
    }
    duk_pop_2(ctx);
    if (size < 8.0) return 1;
    if (size > 64.0) size = 64.0;
    return (int)(size / 8.0);
}

/* CSS px value ("2px" / "0.5px" / "1.5em") for letter/word spacing. */
static double js_canvas_css_px(const char *v, double em) {
    char *end = NULL;
    double n;
    if (!v) return 0.0;
    n = strtod(v, &end);
    if (end == v || !isfinite(n)) return 0.0;
    while (*end == ' ') end++;
    if (*end == 'e' || *end == 'm') return n * em;    /* em / rem */
    return n;                                          /* px / unitless */
}

static void js_canvas_text_spacing(duk_context *ctx, double *letter, double *word) {
    *letter = 0.0; *word = 0.0;
    duk_push_this(ctx);
    duk_get_prop_string(ctx, -1, "letterSpacing");
    if (duk_is_string(ctx, -1)) *letter = js_canvas_css_px(duk_get_string(ctx, -1), 8.0);
    duk_get_prop_string(ctx, -2, "wordSpacing");
    if (duk_is_string(ctx, -1)) *word = js_canvas_css_px(duk_get_string(ctx, -1), 8.0);
    duk_pop_3(ctx);
    if (!isfinite(*letter)) *letter = 0.0;
    if (!isfinite(*word)) *word = 0.0;
}

/* Advance width: every character is 8 units, plus letterSpacing after each
 * character and wordSpacing on top of each space (Chrome's model). */
static double js_canvas_text_width_ex(const char *text, int scale,
                                      double letter, double word) {
    const char *scan = text;
    double w = 0.0;
    /* (88) advance per CODE POINT: "é" is one cell, not two UTF-8 bytes */
    while (scan && *scan) {
        unsigned cp = cwv_utf8_next(&scan);
        w += 8.0 * scale + letter;
        if (cp == ' ') w += word;
    }
    return w;
}

/* Ink extent of a string in the 8x8 bitmap font: first/last row that has a
 * lit pixel, so the TextMetrics bounding boxes describe what is painted. */
static void js_canvas_text_ink(const char *text, int *top, int *bottom) {
    const char *scan = text;
    int first = 8, last = -1;
    while (scan && *scan) {
        const unsigned char *g = cwv_font_glyph(cwv_utf8_next(&scan));
        int gy;
        if (!g) continue;
        for (gy = 0; gy < 8; gy++) {
            if (!g[gy]) continue;
            if (gy < first) first = gy;
            if (gy > last) last = gy;
        }
    }
    *top = first; *bottom = last;
}

static duk_ret_t js_canvas_measure_text(duk_context *ctx) {
    const char *text = duk_safe_to_string(ctx, 0);
    int scale = js_canvas_font_scale(ctx), top = 8, bottom = -1;
    double letter, word, width, ascent, descent;
    js_canvas_text_spacing(ctx, &letter, &word);
    width = js_canvas_text_width_ex(text, scale, letter, word);
    js_canvas_text_ink(text, &top, &bottom);
    if (bottom < 0) { top = 0; bottom = 0; }          /* no ink */
    /* row 7 sits on the alphabetic baseline */
    ascent  = (double)(7 - top) * scale;
    descent = (double)(bottom - 7 + 1) * scale;
    if (ascent  < 0.0) ascent = 0.0;
    if (descent < 0.0) descent = 0.0;
    duk_push_object(ctx);
    duk_push_number(ctx, width);                 duk_put_prop_string(ctx, -2, "width");
    duk_push_number(ctx, ascent);                duk_put_prop_string(ctx, -2, "actualBoundingBoxAscent");
    duk_push_number(ctx, descent);               duk_put_prop_string(ctx, -2, "actualBoundingBoxDescent");
    duk_push_number(ctx, 0.0);                   duk_put_prop_string(ctx, -2, "actualBoundingBoxLeft");
    duk_push_number(ctx, width);                 duk_put_prop_string(ctx, -2, "actualBoundingBoxRight");
    duk_push_number(ctx, 7.0 * scale);           duk_put_prop_string(ctx, -2, "fontBoundingBoxAscent");
    duk_push_number(ctx, 1.0 * scale);           duk_put_prop_string(ctx, -2, "fontBoundingBoxDescent");
    duk_push_number(ctx, 7.0 * scale);           duk_put_prop_string(ctx, -2, "emHeightAscent");
    duk_push_number(ctx, 1.0 * scale);           duk_put_prop_string(ctx, -2, "emHeightDescent");
    duk_push_number(ctx, 0.0);                   duk_put_prop_string(ctx, -2, "alphabeticBaseline");
    duk_push_number(ctx, 7.0 * scale);           duk_put_prop_string(ctx, -2, "hangingBaseline");
    duk_push_number(ctx, -1.0 * scale);          duk_put_prop_string(ctx, -2, "ideographicBaseline");
    return 1;
}

static duk_ret_t js_canvas_draw_text(duk_context *ctx, int outline) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    const char *text = duk_safe_to_string(ctx, 0);
    double x = duk_to_number(ctx, 1), y = duk_to_number(ctx, 2);
    int scale = js_canvas_font_scale(ctx), baseline = 0;
    double width, top, alpha, letter, word, maxw = 0.0, k = 1.0, draw_w;
    int align = 2, rtl = 0;
    size_t ci;
    if (!n || !text || !isfinite(x) || !isfinite(y)) return 0;
    js_canvas_load_comp(ctx);
    js_canvas_load_shadow(ctx);
    js_canvas_load_filter(ctx);
    js_canvas_text_spacing(ctx, &letter, &word);
    width = js_canvas_text_width_ex(text, scale, letter, word);
    if (duk_get_top(ctx) >= 4 && duk_is_number(ctx, 3)) maxw = duk_to_number(ctx, 3);
    if (isfinite(maxw) && maxw > 0.0 && width > maxw && width > 0.0) k = maxw / width;
    draw_w = width * k;
    duk_push_this(ctx);
    /* Chrome: `start`/`end` follow `direction`, `left`/`right` are physical. */
    duk_get_prop_string(ctx, -1, "direction");
    if (duk_is_string(ctx, -1) && !strcmp(duk_get_string(ctx, -1), "rtl")) rtl = 1;
    duk_pop(ctx);
    duk_get_prop_string(ctx, -1, "textAlign");
    if (duk_is_string(ctx, -1)) {
        const char *a = duk_get_string(ctx, -1);
        if (!strcmp(a, "center")) align = 1;
        else if (!strcmp(a, "right")) align = 2;
        else if (!strcmp(a, "left")) align = 0;
        else if (!strcmp(a, "end")) align = rtl ? 0 : 2;
        else align = rtl ? 2 : 0;              /* start (the default) */
    }
    duk_pop(ctx);
    duk_get_prop_string(ctx, -1, "textBaseline");
    if (duk_is_string(ctx, -1)) {
        const char *b = duk_get_string(ctx, -1);
        if (!strcmp(b, "top")) baseline = 1;
        else if (!strcmp(b, "middle")) baseline = 2;
        else if (!strcmp(b, "bottom")) baseline = 3;
        else if (!strcmp(b, "hanging")) baseline = 4;
        else if (!strcmp(b, "ideographic")) baseline = 5;
    }
    duk_pop_2(ctx);
    if (align == 1) x -= draw_w * 0.5;
    else if (align == 2) x -= draw_w;
    /* the bitmap's alphabetic baseline is row 7 of the 8-row cell */
    switch (baseline) {
        case 1: case 4: top = y; break;
        case 2: top = y - 4.0 * scale; break;
        case 3: case 5: top = y - 8.0 * scale; break;
        default: top = y - 7.0 * scale; break;
    }
    alpha = js_canvas_context_alpha(ctx);
    {
        double adv = 0.0;
        const char *cursor = text;
        for (ci = 0; cursor && *cursor && ci < 512; ci++) {
            unsigned cp_now = cwv_utf8_next(&cursor);
            const unsigned char *glyph_rows = cwv_font_glyph(cp_now);
            if (!glyph_rows) { adv += 8.0 + letter; if (cp_now == ' ') adv += word; continue; }
            double cell_x = x + adv * k;
            double cell_w = 8.0 * scale * k;
            int gy, gx;
            for (gy = 0; gy < 8; gy++) {
                unsigned char bits = glyph_rows[gy];
                for (gx = 0; gx < 8; gx++) {
                    int on = (bits & (1u << gx)) != 0;
                    int edge = on && (outline ?
                        !(gx > 0 && (bits & (1u << (gx-1))) &&
                          gx < 7 && (bits & (1u << (gx+1))) &&
                          gy > 0 && (glyph_rows[gy-1] & (1u << gx)) &&
                          gy < 7 && (glyph_rows[gy+1] & (1u << gx))) : 1);
                    if (edge) {
                        double px = cell_x + gx * (cell_w / 8.0);
                        double py = top + gy * scale;
                        double pw = cell_w / 8.0, tx = px, ty = py;
                        if (pw < 1.0) pw = 1.0;
                        if (js_canvas_transform_point(ctx, &tx, &ty) &&
                            tx >= -64 && ty >= -64 && tx < n->canvas_width && ty < n->canvas_height) {
                            int ix = (int)floor(tx), iy = (int)floor(ty);
                            int iw = (int)ceil(pw);
                            if (iw < 1) iw = 1;
                            if (outline) {
                                unsigned color = js_canvas_context_style_color_at(ctx,"strokeStyle",px,py);
                                js_canvas_paint_bounds(n,ix,iy,ix+iw,iy+scale,color,alpha);
                            } else {
                                js_canvas_paint_style_span(ctx,n,"fillStyle",ix,iy,ix+iw,alpha);
                            }
                        }
                    }
                }
            }
            adv += 8.0 * scale + letter;
            if (cp_now == ' ') adv += word;
        }
    }
    n->canvas_dirty = 1;
    return 0;
}
static duk_ret_t js_canvas_fill_text(duk_context *ctx) {
    g_cwv_canvas_ops++;
    g_cwv_ops_text++; return js_canvas_draw_text(ctx, 0); }
static duk_ret_t js_canvas_stroke_text(duk_context *ctx) { return js_canvas_draw_text(ctx, 1); }

static duk_ret_t js_canvas_create_linear_gradient(duk_context *ctx) {
    double coords[4]; int i;
    for (i=0;i<4;i++) { coords[i]=duk_to_number(ctx,i); if (!isfinite(coords[i])) return DUK_RET_RANGE_ERROR; }
    duk_push_object(ctx);
    duk_push_string(ctx,"linear"); duk_put_prop_string(ctx,-2,DUK_HIDDEN_SYMBOL("kind"));
    duk_push_array(ctx);
    for (i=0;i<4;i++) { duk_push_number(ctx,coords[i]); duk_put_prop_index(ctx,-2,(duk_uarridx_t)i); }
    duk_put_prop_string(ctx,-2,DUK_HIDDEN_SYMBOL("coords"));
    duk_push_array(ctx); duk_put_prop_string(ctx,-2,DUK_HIDDEN_SYMBOL("stops"));
    duk_push_c_function(ctx,js_canvas_gradient_add_color_stop,2);
    duk_put_prop_string(ctx,-2,"addColorStop");
    return 1;
}

static duk_ret_t js_canvas_create_radial_gradient(duk_context *ctx) {
    double coords[6]; int i;
    for (i=0;i<6;i++) { coords[i]=duk_to_number(ctx,i); if (!isfinite(coords[i])) return DUK_RET_RANGE_ERROR; }
    if (coords[2] < 0.0 || coords[5] < 0.0) return DUK_RET_RANGE_ERROR;
    duk_push_object(ctx);
    duk_push_string(ctx,"radial"); duk_put_prop_string(ctx,-2,DUK_HIDDEN_SYMBOL("kind"));
    duk_push_array(ctx);
    for (i=0;i<6;i++) { duk_push_number(ctx,coords[i]); duk_put_prop_index(ctx,-2,(duk_uarridx_t)i); }
    duk_put_prop_string(ctx,-2,DUK_HIDDEN_SYMBOL("coords"));
    duk_push_array(ctx); duk_put_prop_string(ctx,-2,DUK_HIDDEN_SYMBOL("stops"));
    duk_push_c_function(ctx,js_canvas_gradient_add_color_stop,2);
    duk_put_prop_string(ctx,-2,"addColorStop");
    return 1;
}

/* fill()/fill(path, rule): scanline fill with the CSS fill rule.
 * Chrome defaults to NONZERO winding (a hole needs an opposite-winding
 * subpath); fill('evenodd') pairs crossings instead.  Overlapping
 * same-direction subpaths therefore fill solid, as in Chrome/Firefox -
 * the previous implementation always paired crossings, which behaved
 * like evenodd regardless of the requested rule. */
static duk_ret_t js_canvas_fill(duk_context *ctx) {
    g_cwv_canvas_ops++;
    g_cwv_ops_fill++;
    js_canvas_load_comp(ctx);
    js_canvas_load_shadow(ctx);
    js_canvas_load_filter(ctx);
    CwvNode *n = js_canvas_node(ctx, NULL);
    CwvCanvasCrossing crossings[CWV_CANVAS_PATH_MAX];
    const char *rule = "nonzero";
    int even_odd, nargs = duk_get_top(ctx);
    int y, i, min_y, max_y;
    double alpha;
    /* fill(path, rule) and fill(rule) are both accepted; a Path2D object
     * is not supported, so its argument is skipped and the rule honoured. */
    if (nargs >= 1) {
        if (duk_is_string(ctx, 0)) rule = duk_get_string(ctx, 0);
        else if (nargs >= 2 && duk_is_string(ctx, 1)) rule = duk_get_string(ctx, 1);
    }
    even_odd = rule && strcmp(rule, "evenodd") == 0;
    if (!n || n->canvas_path_count < 3) return 0;
    /* Limit scan conversion to the path's vertical bounds rather than
       walking every row of the backing store for small/moving shapes. */
    min_y = n->canvas_height;
    max_y = 0;
    for (i = 0; i < n->canvas_path_count; i++) {
        double py = n->canvas_path[i].y;
        int iy0, iy1;
        if (!isfinite(py)) continue;
        iy0 = (int)floor(py);
        iy1 = (int)ceil(py);
        if (iy0 < min_y) min_y = iy0;
        if (iy1 > max_y) max_y = iy1;
    }
    if (min_y < 0) min_y = 0;
    if (max_y > n->canvas_height) max_y = n->canvas_height;
    if (min_y >= max_y) return 0;
    alpha = js_canvas_context_alpha(ctx);
    for (y = min_y; y < max_y; y++) {
        double scan = y + 0.5, previous_x = 0.0;
        int count = 0, winding = 0, parity = 0, have_previous = 0;
        for (i = 0; i < n->canvas_path_count;) {
            int end = js_canvas_path_subpath_end(n, i);
            if (end - i >= 3) {
                int j;
                for (j = i; j < end; j++) {
                    int k = (j + 1 < end) ? j + 1 : i;
                    double x1 = n->canvas_path[j].x, y1 = n->canvas_path[j].y;
                    double x2 = n->canvas_path[k].x, y2 = n->canvas_path[k].y;
                    int direction = 0;
                    if (y1 <= scan && y2 > scan) direction = 1;
                    else if (y2 <= scan && y1 > scan) direction = -1;
                    if (direction && count < CWV_CANVAS_PATH_MAX) {
                        crossings[count].x = x1 + (scan - y1) * (x2 - x1) / (y2 - y1);
                        crossings[count].winding = direction;
                        count++;
                    }
                }
            }
            i = end;
        }
        if (count < 2) continue;
        qsort(crossings, (size_t)count, sizeof(crossings[0]), js_canvas_compare_crossing);
        i = 0;
        while (i < count) {
            double current_x = crossings[i].x;
            int group_winding = 0, group_count = 0;
            int x0, x1;
            if (have_previous && (even_odd ? parity != 0 : winding != 0) && current_x > previous_x) {
                x0 = (int)ceil(previous_x - 0.5);
                x1 = (int)ceil(current_x - 0.5);
                if (x0 < 0) x0 = 0;
                if (x1 > n->canvas_width) x1 = n->canvas_width;
                if (x0 < x1)
                    js_canvas_paint_style_span(ctx, n, "fillStyle", x0, y, x1, alpha);
            }
            while (i < count && fabs(crossings[i].x - current_x) < 1.0e-9) {
                group_winding += crossings[i].winding;
                group_count++;
                i++;
            }
            if (even_odd) parity ^= (group_count & 1);
            else winding += group_winding;
            previous_x = current_x;
            have_previous = 1;
        }
    }
    n->canvas_dirty = 1;
    return 0;
}

static duk_ret_t js_canvas_fill_rect(duk_context *ctx) {
    g_cwv_canvas_ops++;
    g_cwv_ops_rect++;
    js_canvas_load_comp(ctx);
    js_canvas_load_shadow(ctx);
    js_canvas_load_filter(ctx);
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_canvas_context_index(ctx);
    double x, y, w, h, x2, y2;
    CwvNode *n;
    int old_count, old_has;
    CwvCanvasPathPoint *old_points = NULL;
    double old_x, old_y, old_start_x, old_start_y;
    if (!r || idx < 0 || idx >= r->node_count) return 0;
    n = &r->nodes[idx];
    if (!cwv_canvas_enabled() || !js_canvas_ensure(n)) return 0;
    x=duk_to_number(ctx,0); y=duk_to_number(ctx,1);
    w=duk_to_number(ctx,2); h=duk_to_number(ctx,3);
    x2=x+w; y2=y+h;
    if (!isfinite(x)||!isfinite(y)||!isfinite(w)||!isfinite(h)||
        !isfinite(x2)||!isfinite(y2)) return 0;
    {
        double m[6]; int bx0,by0,bx1,by1, per_pixel=0;
        duk_push_this(ctx); duk_get_prop_string(ctx,-1,"fillStyle");
        if (duk_is_object(ctx,-1)) {
            duk_get_prop_string(ctx,-1,DUK_HIDDEN_SYMBOL("kind"));
            per_pixel = duk_is_string(ctx,-1) &&
                (!strcmp(duk_get_string(ctx,-1),"linear") ||
                 !strcmp(duk_get_string(ctx,-1),"radial") ||
                 !strcmp(duk_get_string(ctx,-1),"pattern"));
            duk_pop(ctx);
        }
        duk_pop_2(ctx);
        js_canvas_get_transform(ctx,m);
        if (!per_pixel && m[0]==1.0 && m[1]==0.0 && m[2]==0.0 && m[3]==1.0 && m[4]==0.0 && m[5]==0.0) {
            if (js_canvas_rect_bounds(n,x,y,w,h,&bx0,&by0,&bx1,&by1)) {
                js_canvas_paint_bounds(n,bx0,by0,bx1,by1,
                    js_canvas_context_color(ctx,"fillStyle"),js_canvas_context_alpha(ctx));
                n->canvas_dirty=1;
            }
            return 0;
        }
    }
    if(fabs(x)>1.0e9||fabs(y)>1.0e9||fabs(x2)>1.0e9||fabs(y2)>1.0e9) return 0;
    if (!js_canvas_path_save(n, &old_points, &old_count, &old_has,
                             &old_x, &old_y, &old_start_x, &old_start_y))
        return 0;
    /* fillRect does not modify the current path. Use a temporary closed
       subpath so the same affine transform and scan converter are reused. */
    n->canvas_path_count=0; n->canvas_path_has_current=0;
    (void)js_canvas_path_append(ctx,n,x,y,1,0);
    (void)js_canvas_path_append(ctx,n,x2,y,0,0);
    (void)js_canvas_path_append(ctx,n,x2,y2,0,0);
    (void)js_canvas_path_append(ctx,n,x,y2,0,0);
    (void)js_canvas_fill(ctx);
    js_canvas_path_restore(n, old_points, old_count, old_has, old_x, old_y,
                           old_start_x, old_start_y);
    return 0;
}

/* strokeRect and clearRect are built from a temporary transformed path.  This
 * keeps their geometry consistent with fillRect/path operations and leaves
 * the caller's current path untouched, as required by Canvas 2D. */
static duk_ret_t js_canvas_stroke_rect(duk_context *ctx) {
    js_canvas_load_comp(ctx);
    js_canvas_load_shadow(ctx);
    js_canvas_load_filter(ctx);
    CwvNode *n = js_canvas_node(ctx, NULL);
    int old_count, old_has;
    CwvCanvasPathPoint *old_points = NULL;
    double old_x, old_y, old_start_x, old_start_y;
    double x = duk_to_number(ctx, 0), y = duk_to_number(ctx, 1);
    double w = duk_to_number(ctx, 2), h = duk_to_number(ctx, 3);
    double x2, y2;
    if (!n || !isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h))
        return 0;
    x2 = x + w; y2 = y + h;
    if (!isfinite(x2) || !isfinite(y2) || fabs(x) > 1.0e9 ||
        fabs(y) > 1.0e9 || fabs(x2) > 1.0e9 || fabs(y2) > 1.0e9 ||
        w == 0.0 || h == 0.0) return 0;
    if (!js_canvas_path_save(n, &old_points, &old_count, &old_has,
                             &old_x, &old_y, &old_start_x, &old_start_y))
        return 0;
    n->canvas_path_count = 0;
    n->canvas_path_has_current = 0;
    (void)js_canvas_path_append(ctx, n, x, y, 1, 0);
    (void)js_canvas_path_append(ctx, n, x2, y, 0, 0);
    (void)js_canvas_path_append(ctx, n, x2, y2, 0, 0);
    (void)js_canvas_path_append(ctx, n, x, y2, 0, 0);
    (void)js_canvas_path_append(ctx, n, x, y, 0, 0);
    (void)js_canvas_stroke(ctx);
    js_canvas_path_restore(n, old_points, old_count, old_has, old_x, old_y,
                           old_start_x, old_start_y);
    return 0;
}

/* Clear the even-odd interior of the current path.  The path has already
 * been transformed when its points were recorded; unlike fill(), clearing
 * ignores fillStyle/globalAlpha and writes transparent black. */
static void js_canvas_clear_path(CwvNode *n) {
    int y, i, min_y, max_y = 0;
    double intersections[CWV_CANVAS_PATH_MAX];
    if (!n || !n->canvas_pixels || n->canvas_path_count < 3) return;
    min_y = n->canvas_height;
    for (i = 0; i < n->canvas_path_count; i++) {
        int iy0 = (int)floor(n->canvas_path[i].y);
        int iy1 = (int)ceil(n->canvas_path[i].y);
        if (iy0 < min_y) min_y = iy0;
        if (iy1 > max_y) max_y = iy1;
    }
    if (min_y < 0) min_y = 0;
    if (max_y > n->canvas_height) max_y = n->canvas_height;
    for (y = min_y; y < max_y; y++) {
        double scan = y + 0.5;
        int count = 0;
        for (i = 0; i < n->canvas_path_count;) {
            int end = js_canvas_path_subpath_end(n, i);
            if (end - i >= 3) {
                int j;
                for (j = i; j < end; j++) {
                    int k = (j + 1 < end) ? j + 1 : i;
                    double x1 = n->canvas_path[j].x;
                    double y1 = n->canvas_path[j].y;
                    double x2 = n->canvas_path[k].x;
                    double y2 = n->canvas_path[k].y;
                    if ((y1 <= scan && y2 > scan) ||
                        (y2 <= scan && y1 > scan)) {
                        double x = x1 + (scan - y1) * (x2 - x1) / (y2 - y1);
                        if (count < CWV_CANVAS_PATH_MAX)
                            intersections[count++] = x;
                    }
                }
            }
            i = end;
        }
        if (count >= 2) {
            qsort(intersections, (size_t)count, sizeof(intersections[0]),
                  js_canvas_compare_double);
            for (i = 0; i + 1 < count; i += 2) {
                int x0 = (int)floor(intersections[i]);
                int x1 = (int)ceil(intersections[i + 1]);
                if (x0 < 0) x0 = 0;
                if (x1 > n->canvas_width) x1 = n->canvas_width;
                if (x0 < x1) {
                    if (!n->canvas_clip_mask) {
                        memset(n->canvas_pixels +
                               ((size_t)y * n->canvas_width + (size_t)x0) * 4u,
                               0, (size_t)(x1 - x0) * 4u);
                    } else {
                        int x;
                        for (x = x0; x < x1; x++) {
                            size_t pixel_index = (size_t)y * n->canvas_width + (size_t)x;
                            if (n->canvas_clip_mask[pixel_index])
                                memset(n->canvas_pixels + pixel_index * 4u, 0, 4u);
                        }
                    }
                }
            }
        }
    }
    n->canvas_dirty = 1;
}

static duk_ret_t js_canvas_clear_rect(duk_context *ctx) {
    g_cwv_canvas_ops++;
    g_cwv_ops_clear++;
    CwvNode *n = js_canvas_node(ctx, NULL);
    int old_count, old_has;
    CwvCanvasPathPoint *old_points = NULL;
    double old_x, old_y, old_start_x, old_start_y;
    double x = duk_to_number(ctx, 0), y = duk_to_number(ctx, 1);
    double w = duk_to_number(ctx, 2), h = duk_to_number(ctx, 3);
    double x2, y2;
    if (!n || !isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h))
        return 0;
    x2 = x + w; y2 = y + h;
    if (!isfinite(x2) || !isfinite(y2) || fabs(x) > 1.0e9 ||
        fabs(y) > 1.0e9 || fabs(x2) > 1.0e9 || fabs(y2) > 1.0e9 ||
        w == 0.0 || h == 0.0) return 0;
    if (!js_canvas_path_save(n, &old_points, &old_count, &old_has,
                             &old_x, &old_y, &old_start_x, &old_start_y))
        return 0;
    n->canvas_path_count = 0;
    n->canvas_path_has_current = 0;
    (void)js_canvas_path_append(ctx, n, x, y, 1, 0);
    (void)js_canvas_path_append(ctx, n, x2, y, 0, 0);
    (void)js_canvas_path_append(ctx, n, x2, y2, 0, 0);
    (void)js_canvas_path_append(ctx, n, x, y2, 0, 0);
    (void)js_canvas_path_append(ctx, n, x, y, 0, 0);
    js_canvas_clear_path(n);
    js_canvas_path_restore(n, old_points, old_count, old_has, old_x, old_y,
                           old_start_x, old_start_y);
    return 0;
}

/* drawImage accepts a DOM <img> element or another canvas element. Image
 * textures are read back through the platform seam into the same RGBA
 * backing store used by all other Canvas operations; this keeps subsequent
 * fills/strokes correctly layered above the image. */
static duk_ret_t js_canvas_draw_image(duk_context *ctx) {
    g_cwv_canvas_ops++;
    g_cwv_ops_image++;
    js_canvas_load_comp(ctx);
    js_canvas_load_shadow(ctx);
    js_canvas_load_filter(ctx);
    CwvRenderer *r = js_get_renderer(ctx);
    CwvNode *dst = js_canvas_node(ctx, NULL), *src_node = NULL;
    int src_idx, argc = duk_get_top(ctx), swidth, sheight;
    const unsigned char *source_pixels = NULL;
    unsigned char *readback = NULL;
    double sx=0, sy=0, sw=0, sh=0, dx=0, dy=0, dw=0, dh=0;
    double m[6], det, minx, miny, maxx, maxy, alpha;
    int x0,y0,x1,y1,x,y,smooth;
    if (!r || !dst || argc < 3 || (argc != 3 && argc != 5 && argc != 9) ||
        !duk_is_object(ctx,0)) return 0;
    duk_get_prop_string(ctx,0,DUK_HIDDEN_SYMBOL("idx"));
    src_idx=duk_get_int_default(ctx,-1,-1); duk_pop(ctx);
    if (src_idx < 0 || src_idx >= r->node_count) return 0;
    src_node=&r->nodes[src_idx];
    if (src_node->is_canvas && src_node->canvas_pixels) {
        swidth=src_node->canvas_width; sheight=src_node->canvas_height;
        if (src_node == dst) {
            readback=(unsigned char *)malloc((size_t)swidth*(size_t)sheight*4u);
            if (!readback) return 0;
            memcpy(readback,src_node->canvas_pixels,(size_t)swidth*(size_t)sheight*4u);
            source_pixels=readback;
        } else source_pixels=src_node->canvas_pixels;
    } else if (src_node->is_image && src_node->image) {
        swidth=cwv_tex_width(src_node->image); sheight=cwv_tex_height(src_node->image);
        if (swidth<=0 || sheight<=0 || (size_t)swidth*(size_t)sheight > (size_t)4*1024*1024) return 0;
        readback=(unsigned char *)malloc((size_t)swidth*(size_t)sheight*4u);
        if (!readback) return 0;
        if (!cwv_tex_read_rgba_buffer(src_node->image,readback,swidth,sheight)) { free(readback); return 0; }
        source_pixels=readback;
    } else {
        /* (114) A drawImage whose source has no bitmap draws nothing at all
         * and says nothing, which is indistinguishable from a black screen. */
        if (r && r->js && g_cwv_drawimage_warn < 8) {
            char note[VW_CONSOLE_LINE];
            g_cwv_drawimage_warn++;
            snprintf(note, sizeof(note),
                     "drawImage: source <%s> has no bitmap (is_image=%d image=%p)",
                     src_node->tag, src_node->is_image, src_node->image);
            js_console_add(r->js, "hint", note);
        }
        return 0;
    }
    if (r && r->js && g_cwv_drawimage_warn < 5) {
        char note[VW_CONSOLE_LINE];
        g_cwv_drawimage_warn++;
        snprintf(note, sizeof(note),
                 "drawImage argc=%d src %dx%d args=%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f",
                 argc, swidth, sheight, duk_to_number(ctx,1), duk_to_number(ctx,2),
                 argc > 4 ? duk_to_number(ctx,3) : -1.0,
                 argc > 4 ? duk_to_number(ctx,4) : -1.0,
                 argc > 8 ? duk_to_number(ctx,5) : -1.0,
                 argc > 8 ? duk_to_number(ctx,6) : -1.0,
                 argc > 8 ? duk_to_number(ctx,7) : -1.0,
                 argc > 8 ? duk_to_number(ctx,8) : -1.0);
        js_console_add(r->js, "hint", note);
    }
    if (swidth > 900 || sheight > 900) g_cwv_img_page++;
    else g_cwv_img_surface++;
    if (argc == 3) {
        dx=duk_to_number(ctx,1); dy=duk_to_number(ctx,2);
        sw=swidth; sh=sheight; dw=sw; dh=sh;
    } else if (argc == 5) {
        dx=duk_to_number(ctx,1); dy=duk_to_number(ctx,2);
        dw=duk_to_number(ctx,3); dh=duk_to_number(ctx,4);
        sw=swidth; sh=sheight;
    } else {
        sx=duk_to_number(ctx,1); sy=duk_to_number(ctx,2);
        sw=duk_to_number(ctx,3); sh=duk_to_number(ctx,4);
        dx=duk_to_number(ctx,5); dy=duk_to_number(ctx,6);
        dw=duk_to_number(ctx,7); dh=duk_to_number(ctx,8);
    }
    if (!isfinite(sx)||!isfinite(sy)||!isfinite(sw)||!isfinite(sh)||
        !isfinite(dx)||!isfinite(dy)||!isfinite(dw)||!isfinite(dh)||
        !isfinite(sx+sw)||!isfinite(sy+sh)||!isfinite(dx+dw)||!isfinite(dy+dh)||
        sw<=0||sh<=0||dw<=0||dh<=0) {
        free(readback); return 0;
    }
    /* (86) An out-of-image source rectangle is CLAMPED and the destination
     * is scaled proportionally, exactly as Chrome/Firefox do.  The old code
     * rejected the whole draw, so Piskel-style tiles taken from the edge of
     * an atlas silently disappeared. */
    if (sx < 0) {
        double cut = -sx;
        dx += cut * dw / sw; dw -= cut * dw / sw; sw -= cut; sx = 0;
    }
    if (sy < 0) {
        double cut = -sy;
        dy += cut * dh / sh; dh -= cut * dh / sh; sh -= cut; sy = 0;
    }
    if (sx + sw > (double)swidth) {
        double cut = sx + sw - (double)swidth;
        dw -= cut * dw / sw; sw = (double)swidth - sx;
    }
    if (sy + sh > (double)sheight) {
        double cut = sy + sh - (double)sheight;
        dh -= cut * dh / sh; sh = (double)sheight - sy;
    }
    if (sw <= 0.0 || sh <= 0.0 || dw <= 0.0 || dh <= 0.0) {
        free(readback); return 0;
    }
    js_canvas_get_transform(ctx,m);
    det=m[0]*m[3]-m[1]*m[2];
    if (!isfinite(det) || fabs(det)<1.0e-12) { free(readback); return 0; }
    {
        double px[4]={dx,dx+dw,dx+dw,dx};
        double py[4]={dy,dy,dy+dh,dy+dh};
        int k;
        minx=miny=1.0e30; maxx=maxy=-1.0e30;
        for(k=0;k<4;k++) {
            double tx=m[0]*px[k]+m[2]*py[k]+m[4];
            double ty=m[1]*px[k]+m[3]*py[k]+m[5];
            if(tx<minx)minx=tx;
            if(tx>maxx)maxx=tx;
            if(ty<miny)miny=ty;
            if(ty>maxy)maxy=ty;
        }
    }
    if(!isfinite(minx)||!isfinite(miny)||!isfinite(maxx)||!isfinite(maxy)||
       maxx<=0||maxy<=0||minx>=dst->canvas_width||miny>=dst->canvas_height) {
        free(readback); return 0;
    }
    if(minx<0)minx=0;
    if(miny<0)miny=0;
    if(maxx>dst->canvas_width)maxx=dst->canvas_width;
    if(maxy>dst->canvas_height)maxy=dst->canvas_height;
    x0=(int)floor(minx); y0=(int)floor(miny); x1=(int)ceil(maxx); y1=(int)ceil(maxy);
    alpha=js_canvas_context_alpha(ctx);
    smooth = 1;
    duk_push_this(ctx); duk_get_prop_string(ctx, -1, "imageSmoothingEnabled");
    if (duk_is_boolean(ctx, -1)) smooth = duk_get_boolean(ctx, -1);
    duk_pop_2(ctx);
    for(y=y0;y<y1;y++) for(x=x0;x<x1;x++) {
        double px=x+0.5-m[4], py=y+0.5-m[5];
        double ux=(m[3]*px-m[2]*py)/det;
        double uy=(-m[1]*px+m[0]*py)/det;
        double u=(ux-dx)/dw, v=(uy-dy)/dh;
        int ix,iy; const unsigned char *p; unsigned color;
        if(u<0||v<0||u>=1||v>=1) continue;
        if (smooth) {
            double fx = sx + u * sw - 0.5, fy = sy + v * sh - 0.5;
            int ix0 = (int)floor(fx), iy0 = (int)floor(fy);
            double tx = fx - ix0, ty = fy - iy0;
            double acc[4] = {0,0,0,0}, wsum = 0.0;
            int oy, ox;
            for (oy = 0; oy < 2; oy++) for (ox = 0; ox < 2; ox++) {
                int sxx = ix0 + ox, syy = iy0 + oy;
                double wgt = (ox ? tx : 1.0 - tx) * (oy ? ty : 1.0 - ty);
                const unsigned char *sp;
                double sa2;
                if (wgt <= 0.0) continue;
                if (sxx < 0) sxx = 0;
                if (syy < 0) syy = 0;
                if (sxx >= swidth) sxx = swidth - 1;
                if (syy >= sheight) syy = sheight - 1;
                sp = source_pixels + 4u * ((size_t)syy * swidth + (size_t)sxx);
                sa2 = (sp[3] / 255.0) * wgt;          /* premultiplied */
                acc[0] += sp[0] * sa2; acc[1] += sp[1] * sa2; acc[2] += sp[2] * sa2;
                acc[3] += sa2;
                wsum += wgt;
            }
            if (acc[3] > 0.0001 && wsum > 0.0001) {
                unsigned rr = (unsigned)(acc[0] / acc[3] + 0.5);
                unsigned gg = (unsigned)(acc[1] / acc[3] + 0.5);
                unsigned bb = (unsigned)(acc[2] / acc[3] + 0.5);
                unsigned aa = (unsigned)((acc[3] / wsum) * 255.0 + 0.5);
                if (rr > 255) rr = 255;
                if (gg > 255) gg = 255;
                if (bb > 255) bb = 255;
                if (aa > 255) aa = 255;
                color = rr | (gg << 8) | (bb << 16) | (aa << 24);
                js_canvas_paint_bounds(dst,x,y,x+1,y+1,color,alpha);
            }
            continue;
        }
        ix=(int)(sx+u*sw); iy=(int)(sy+v*sh);
        if(ix<0||iy<0||ix>=swidth||iy>=sheight) continue;
        p=source_pixels+4u*((size_t)iy*swidth+(size_t)ix);
        color=(unsigned)p[0]|((unsigned)p[1]<<8)|((unsigned)p[2]<<16)|((unsigned)p[3]<<24);
        js_canvas_paint_bounds(dst,x,y,x+1,y+1,color,alpha);
    }
    dst->canvas_dirty=1;
    free(readback);
    return 0;
}

/* CanvasPattern stores a bounded RGBA snapshot.  This avoids repeatedly
 * reading a console texture during every pixel sample and keeps pattern
 * rasterization identical across platform backends. */
static duk_ret_t js_canvas_create_pattern(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int src_idx, width, height;
    const char *repetition = duk_is_undefined(ctx, 1) ? "repeat" : duk_safe_to_string(ctx, 1);
    CwvNode *source;
    unsigned char *temporary = NULL;
    const unsigned char *pixels = NULL;
    size_t bytes;
    if (!r || !duk_is_object(ctx, 0)) { duk_push_null(ctx); return 1; }
    if (strcmp(repetition, "repeat") && strcmp(repetition, "repeat-x") &&
        strcmp(repetition, "repeat-y") && strcmp(repetition, "no-repeat")) {
        duk_push_null(ctx); return 1;
    }
    duk_get_prop_string(ctx, 0, DUK_HIDDEN_SYMBOL("idx"));
    src_idx = duk_get_int_default(ctx, -1, -1); duk_pop(ctx);
    if (src_idx < 0 || src_idx >= r->node_count) { duk_push_null(ctx); return 1; }
    source = &r->nodes[src_idx];
    if (source->is_canvas && js_canvas_ensure(source) && source->canvas_pixels) {
        width = source->canvas_width; height = source->canvas_height;
        pixels = source->canvas_pixels;
    } else if (source->is_image && source->image) {
        width = cwv_tex_width(source->image); height = cwv_tex_height(source->image);
        if (width <= 0 || height <= 0 || (size_t)width * (size_t)height > 4u * 1024u * 1024u)
            { duk_push_null(ctx); return 1; }
        temporary = (unsigned char *)malloc((size_t)width * (size_t)height * 4u);
        if (!temporary || !cwv_tex_read_rgba_buffer(source->image, temporary, width, height)) {
            free(temporary); duk_push_null(ctx); return 1;
        }
        pixels = temporary;
    } else { duk_push_null(ctx); return 1; }
    if (width <= 0 || height <= 0 || (size_t)width * (size_t)height > 4u * 1024u * 1024u) {
        free(temporary); duk_push_null(ctx); return 1;
    }
    bytes = (size_t)width * (size_t)height * 4u;
    duk_push_object(ctx);
    duk_push_string(ctx, "pattern"); duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("kind"));
    duk_push_int(ctx, width); duk_put_prop_string(ctx, -2, "width");
    duk_push_int(ctx, height); duk_put_prop_string(ctx, -2, "height");
    duk_push_string(ctx, repetition); duk_put_prop_string(ctx, -2, "repetition");
    {
        void *buffer = duk_push_fixed_buffer(ctx, (duk_size_t)bytes);
        if (!buffer) { free(temporary); duk_pop(ctx); duk_push_null(ctx); return 1; }
        memcpy(buffer, pixels, bytes);
        duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("data"));
    }
    free(temporary);
    return 1;
}

static int js_canvas_image_data_dimensions(int width, int height, size_t *bytes) {
    size_t pixels;
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096) return 0;
    pixels = (size_t)width * (size_t)height;
    if (pixels > 4u * 1024u * 1024u || pixels > ((size_t)-1) / 4u) return 0;
    *bytes = pixels * 4u;
    return 1;
}

static void js_canvas_push_image_data(duk_context *ctx, int width, int height,
                                      const unsigned char *pixels) {
    size_t bytes;
    void *buffer;
    if (!js_canvas_image_data_dimensions(width, height, &bytes)) {
        duk_push_null(ctx); return;
    }
    duk_push_object(ctx);
    duk_push_int(ctx, width); duk_put_prop_string(ctx, -2, "width");
    duk_push_int(ctx, height); duk_put_prop_string(ctx, -2, "height");
    buffer = duk_push_fixed_buffer(ctx, (duk_size_t)bytes);
    if (!buffer) { duk_pop_2(ctx); duk_push_null(ctx); return; }
    if (pixels) memcpy(buffer, pixels, bytes); else memset(buffer, 0, bytes);
    duk_push_buffer_object(ctx, -1, 0, (duk_size_t)bytes, DUK_BUFOBJ_UINT8CLAMPEDARRAY);
    duk_dup(ctx, -1); duk_put_prop_string(ctx, -4, "data");
    duk_dup(ctx, -2); duk_put_prop_string(ctx, -4, DUK_HIDDEN_SYMBOL("data"));
    duk_pop_2(ctx);
}

static duk_ret_t js_canvas_create_image_data(duk_context *ctx) {
    int width, height;
    if (duk_is_object(ctx, 0)) {
        duk_get_prop_string(ctx, 0, "width"); width = duk_get_int_default(ctx, -1, 0); duk_pop(ctx);
        duk_get_prop_string(ctx, 0, "height"); height = duk_get_int_default(ctx, -1, 0); duk_pop(ctx);
    } else { width = duk_to_int(ctx, 0); height = duk_to_int(ctx, 1); }
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096 ||
        (size_t)width * (size_t)height > 4u * 1024u * 1024u)
        return DUK_RET_RANGE_ERROR;
    js_canvas_push_image_data(ctx, width, height, NULL);
    return 1;
}

static duk_ret_t js_canvas_get_image_data(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    int sx = duk_to_int(ctx, 0), sy = duk_to_int(ctx, 1);
    int width = duk_to_int(ctx, 2), height = duk_to_int(ctx, 3);
    unsigned char *pixels;
    size_t bytes;
    int x, y;
    if (!n || width <= 0 || height <= 0 ||
        !js_canvas_image_data_dimensions(width, height, &bytes)) return DUK_RET_RANGE_ERROR;
    pixels = (unsigned char *)calloc(1, bytes);
    if (!pixels) return DUK_RET_ERROR;
    for (y = 0; y < height; y++) for (x = 0; x < width; x++) {
        int64_t dx = (int64_t)sx + x, dy = (int64_t)sy + y;
        if (dx >= 0 && dy >= 0 && dx < n->canvas_width && dy < n->canvas_height) {
            memcpy(pixels + 4u * ((size_t)y * (size_t)width + (size_t)x),
                   n->canvas_pixels + 4u * ((size_t)dy * (size_t)n->canvas_width + (size_t)dx), 4u);
        }
    }
    js_canvas_push_image_data(ctx, width, height, pixels);
    free(pixels);
    return 1;
}

static duk_ret_t js_canvas_put_image_data(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    int width, height, dx, dy, sx0 = 0, sy0 = 0, sx1, sy1, x, y;
    duk_size_t data_size = 0;
    unsigned char *data;
    size_t expected;
    if (!n || !duk_is_object(ctx, 0)) return 0;
    duk_get_prop_string(ctx, 0, "width"); width = duk_get_int_default(ctx, -1, 0); duk_pop(ctx);
    duk_get_prop_string(ctx, 0, "height"); height = duk_get_int_default(ctx, -1, 0); duk_pop(ctx);
    duk_get_prop_string(ctx, 0, DUK_HIDDEN_SYMBOL("data"));
    data = (unsigned char *)duk_get_buffer_data(ctx, -1, &data_size);
    if (!js_canvas_image_data_dimensions(width, height, &expected) || !data || data_size < expected) {
        duk_pop(ctx); return 0;
    }
    dx = duk_to_int(ctx, 1); dy = duk_to_int(ctx, 2);
    sx1 = width; sy1 = height;
    if (duk_get_top(ctx) >= 7) {
        int64_t dirty_x = duk_to_int(ctx, 3), dirty_y = duk_to_int(ctx, 4);
        int64_t dirty_w = duk_to_int(ctx, 5), dirty_h = duk_to_int(ctx, 6);
        int64_t dirty_right, dirty_bottom;
        if (dirty_w < 0) { dirty_x += dirty_w; dirty_w = -dirty_w; }
        if (dirty_h < 0) { dirty_y += dirty_h; dirty_h = -dirty_h; }
        dirty_right = dirty_x + dirty_w; dirty_bottom = dirty_y + dirty_h;
        if (dirty_x < 0) dirty_x = 0;
        if (dirty_y < 0) dirty_y = 0;
        if (dirty_right > width) dirty_right = width;
        if (dirty_bottom > height) dirty_bottom = height;
        if (dirty_right < dirty_x) dirty_right = dirty_x;
        if (dirty_bottom < dirty_y) dirty_bottom = dirty_y;
        sx0 = (int)dirty_x; sy0 = (int)dirty_y;
        sx1 = (int)dirty_right; sy1 = (int)dirty_bottom;
    }
    for (y = sy0; y < sy1; y++) for (x = sx0; x < sx1; x++) {
        int64_t tx = (int64_t)dx + x, ty = (int64_t)dy + y;
        if (tx >= 0 && ty >= 0 && tx < n->canvas_width && ty < n->canvas_height) {
            memcpy(n->canvas_pixels + 4u * ((size_t)ty * (size_t)n->canvas_width + (size_t)tx),
                   data + 4u * ((size_t)y * (size_t)width + (size_t)x), 4u);
        }
    }
    duk_pop(ctx);
    n->canvas_dirty = 1;
    return 0;
}


/* ==========================================================================
 * (86) Canvas 2D API completion.
 * arcTo / roundRect / isPointInPath / isPointInStroke / reset /
 * createConicGradient.  Semantics follow the WHATWG HTML 2D context spec,
 * i.e. what Chrome and Firefox implement.
 * ========================================================================*/

/* device-space point -> user space (inverse of the current CTM) */
static int js_canvas_inverse_point(duk_context *ctx, double *x, double *y) {
    double m[6], det, dx, dy;
    js_canvas_get_transform(ctx, m);
    det = m[0] * m[3] - m[1] * m[2];
    if (fabs(det) < 1.0e-12) return 0;
    dx = *x - m[4]; dy = *y - m[5];
    *x = ( m[3] * dx - m[2] * dy) / det;
    *y = (-m[1] * dx + m[0] * dy) / det;
    return isfinite(*x) && isfinite(*y);
}

/* The path stores device-space points; arcTo needs the current point in the
 * user space the page draws in, so undo the CTM. */
static int js_canvas_current_user_point(duk_context *ctx, CwvNode *n,
                                        double *x, double *y) {
    if (!n || !n->canvas_path_has_current) return 0;
    *x = n->canvas_path_x; *y = n->canvas_path_y;
    return js_canvas_inverse_point(ctx, x, y);
}

/* Append `steps` samples of an arc (user space) and leave the current point
 * on its end.  The first sample opens a subpath when `move` is set. */
static void js_canvas_arc_samples(duk_context *ctx, CwvNode *n,
                                  double cx, double cy, double r,
                                  double a0, double a1, int move) {
    int i, steps = (int)ceil(fabs(a1 - a0) * r / 2.0);
    if (steps < 4) steps = 4;
    if (steps > 96) steps = 96;
    for (i = 0; i <= steps; i++) {
        double a = a0 + (a1 - a0) * (double)i / (double)steps;
        (void)js_canvas_path_append(ctx, n, cx + cos(a) * r, cy + sin(a) * r,
                                    i == 0 && move, 0);
    }
}

static duk_ret_t js_canvas_arc_to(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    double x1 = duk_to_number(ctx, 0), y1 = duk_to_number(ctx, 1);
    double x2 = duk_to_number(ctx, 2), y2 = duk_to_number(ctx, 3);
    double r  = duk_to_number(ctx, 4);
    double x0, y0, ux, uy, vx, vy, lu, lv, cos_t, theta, d, cx, cy;
    double a0, a1, sweep;
    if (!n) return 0;
    if (!isfinite(x1) || !isfinite(y1) || !isfinite(x2) || !isfinite(y2) || !isfinite(r))
        return 0;
    if (r < 0.0) return duk_error(ctx, DUK_ERR_RANGE_ERROR, "IndexSizeError: negative arcTo radius");
    if (!js_canvas_current_user_point(ctx, n, &x0, &y0)) {
        /* no current point: arcTo is a moveTo(x1,y1) per spec */
        (void)js_canvas_path_append(ctx, n, x1, y1, 1, 0);
        return 0;
    }
    ux = x0 - x1; uy = y0 - y1; vx = x2 - x1; vy = y2 - y1;
    lu = sqrt(ux * ux + uy * uy); lv = sqrt(vx * vx + vy * vy);
    if (lu < 1.0e-9 || lv < 1.0e-9 || r < 1.0e-9) {
        (void)js_canvas_path_append(ctx, n, x1, y1, 0, 0);
        return 0;
    }
    ux /= lu; uy /= lu; vx /= lv; vy /= lv;
    cos_t = ux * vx + uy * vy;
    if (cos_t > 1.0) cos_t = 1.0;
    if (cos_t < -1.0) cos_t = -1.0;
    theta = acos(cos_t);
    if (theta < 1.0e-6 || fabs(theta - 3.14159265358979) < 1.0e-6) {
        /* collinear: the spec falls back to a straight line */
        (void)js_canvas_path_append(ctx, n, x1, y1, 0, 0);
        return 0;
    }
    d = r / tan(theta * 0.5);              /* tangent distance from P1 */
    {
        double t1x = x1 + ux * d, t1y = y1 + uy * d;
        double t2x = x1 + vx * d, t2y = y1 + vy * d;
        double wx = ux + vx, wy = uy + vy, lw = sqrt(wx * wx + wy * wy);
        if (lw < 1.0e-9) { (void)js_canvas_path_append(ctx, n, x1, y1, 0, 0); return 0; }
        cx = x1 + (wx / lw) * (r / sin(theta * 0.5));
        cy = y1 + (wy / lw) * (r / sin(theta * 0.5));
        a0 = atan2(t1y - cy, t1x - cx);
        a1 = atan2(t2y - cy, t2x - cx);
        sweep = a1 - a0;
        while (sweep >  3.14159265358979) sweep -= 2.0 * 3.14159265358979;
        while (sweep < -3.14159265358979) sweep += 2.0 * 3.14159265358979;
        (void)js_canvas_path_append(ctx, n, t1x, t1y, 0, 0);
        js_canvas_arc_samples(ctx, n, cx, cy, r, a0, a0 + sweep, 0);
    }
    return 0;
}

/* roundRect(x, y, w, h [, radii]) - radii: number | [tl, tr, br, bl] */
static duk_ret_t js_canvas_round_rect(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    double x = duk_to_number(ctx, 0), y = duk_to_number(ctx, 1);
    double w = duk_to_number(ctx, 2), h = duk_to_number(ctx, 3);
    double r[4] = {0.0, 0.0, 0.0, 0.0};
    if (!n) return 0;
    if (!isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h)) return 0;
    if (duk_is_number(ctx, 4)) {
        r[0] = r[1] = r[2] = r[3] = duk_to_number(ctx, 4);
    } else if (duk_is_object(ctx, 4)) {
        duk_size_t len = 0;
        duk_get_prop_string(ctx, 4, "length");
        len = (duk_size_t)duk_get_number_default(ctx, -1, 0);
        duk_pop(ctx);
        {
            int i, cnt = (int)len;
            if (cnt > 4) cnt = 4;
            for (i = 0; i < cnt; i++) {
                duk_get_prop_index(ctx, 4, (duk_uarridx_t)i);
                r[i] = duk_get_number_default(ctx, -1, 0.0);
                duk_pop(ctx);
            }
            if (cnt == 1) { r[1] = r[2] = r[3] = r[0]; }
            else if (cnt == 2) { r[2] = r[0]; r[3] = r[1]; }
            else if (cnt == 3) { r[3] = r[1]; }
        }
    }
    if (r[0] < 0 || r[1] < 0 || r[2] < 0 || r[3] < 0)
        return duk_error(ctx, DUK_ERR_RANGE_ERROR, "IndexSizeError: negative roundRect radius");
    if (w < 0) { x += w; w = -w; }
    if (h < 0) { y += h; h = -h; }
    {   /* radii are clamped like CSS: no corner may exceed half the side */
        double lim = (w < h ? w : h) * 0.5;
        int i;
        for (i = 0; i < 4; i++) if (r[i] > lim) r[i] = lim;
    }
    (void)js_canvas_path_append(ctx, n, x + r[0], y, 1, 0);
    (void)js_canvas_path_append(ctx, n, x + w - r[1], y, 0, 0);
    if (r[1] > 0) js_canvas_arc_samples(ctx, n, x + w - r[1], y + r[1], r[1], -1.5707963, 0.0, 0);
    (void)js_canvas_path_append(ctx, n, x + w, y + h - r[2], 0, 0);
    if (r[2] > 0) js_canvas_arc_samples(ctx, n, x + w - r[2], y + h - r[2], r[2], 0.0, 1.5707963, 0);
    (void)js_canvas_path_append(ctx, n, x + r[3], y + h, 0, 0);
    if (r[3] > 0) js_canvas_arc_samples(ctx, n, x + r[3], y + h - r[3], r[3], 1.5707963, 3.1415926, 0);
    (void)js_canvas_path_append(ctx, n, x, y + r[0], 0, 0);
    if (r[0] > 0) js_canvas_arc_samples(ctx, n, x + r[0], y + r[0], r[0], 3.1415926, 4.7123889, 0);
    n->canvas_path_has_current = 1;
    n->canvas_path_start_x = x + r[0];
    n->canvas_path_start_y = y;
    return 0;
}

/* Shared hit test over the current path (device space, crossings at y). */
static int js_canvas_path_contains(CwvNode *n, double px, double py, int even_odd) {
    CwvCanvasCrossing crossings[CWV_CANVAS_PATH_MAX];
    int i, count = 0, winding = 0, parity = 0, inside = 0;
    double scan = py + 0.5;
    if (!n || !n->canvas_path_count) return 0;
    for (i = 0; i < n->canvas_path_count;) {
        int end = js_canvas_path_subpath_end(n, i), j;
        if (end - i >= 2) for (j = i; j < end; j++) {
            int k = (j + 1 < end) ? j + 1 : i;
            double x1 = n->canvas_path[j].x, y1 = n->canvas_path[j].y;
            double x2 = n->canvas_path[k].x, y2 = n->canvas_path[k].y;
            int dir = 0;
            if (y1 <= scan && y2 > scan) dir = 1;
            else if (y2 <= scan && y1 > scan) dir = -1;
            if (dir && count < CWV_CANVAS_PATH_MAX) {
                crossings[count].x = x1 + (scan - y1) * (x2 - x1) / (y2 - y1);
                crossings[count].winding = dir;
                count++;
            }
        }
        i = end;
    }
    if (!count) return 0;
    qsort(crossings, (size_t)count, sizeof(crossings[0]), js_canvas_compare_crossing);
    for (i = 0; i < count; i++) {
        winding += crossings[i].winding;
        parity ^= 1;
        if (i + 1 < count) {
            int hit = even_odd ? parity : (winding != 0);
            if (hit && px >= crossings[i].x && px < crossings[i + 1].x) inside = 1;
        }
    }
    return inside;
}

static duk_ret_t js_canvas_is_point_in_path(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    double x, y;
    const char *rule;
    int even_odd;
    if (!n) { duk_push_false(ctx); return 1; }
    /* fill()/isPointInPath(path, x, y) forms: skip a leading path object */
    if (duk_is_object(ctx, 0) && !duk_is_string(ctx, 0)) {
        x = duk_to_number(ctx, 1); y = duk_to_number(ctx, 2);
        rule = duk_is_string(ctx, 3) ? duk_get_string(ctx, 3) : "nonzero";
    } else {
        x = duk_to_number(ctx, 0); y = duk_to_number(ctx, 1);
        rule = duk_is_string(ctx, 2) ? duk_get_string(ctx, 2) : "nonzero";
    }
    if (!js_canvas_transform_point(ctx, &x, &y)) { duk_push_false(ctx); return 1; }
    even_odd = rule && !strcmp(rule, "evenodd");
    duk_push_boolean(ctx, js_canvas_path_contains(n, x, y, even_odd));
    return 1;
}

/* distance from p to segment ab */
static double js_canvas_seg_dist(double px, double py, double ax, double ay,
                                 double bx, double by) {
    double vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
    double len2 = vx * vx + vy * vy, t = 0.0;
    if (len2 > 1.0e-12) {
        t = (wx * vx + wy * vy) / len2;
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
    }
    wx = px - (ax + vx * t); wy = py - (ay + vy * t);
    return sqrt(wx * wx + wy * wy);
}

static duk_ret_t js_canvas_is_point_in_stroke(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    double x, y, m[6], half, scale;
    if (!n) { duk_push_false(ctx); return 1; }
    if (duk_is_object(ctx, 0) && !duk_is_string(ctx, 0)) {
        x = duk_to_number(ctx, 1); y = duk_to_number(ctx, 2);
    } else {
        x = duk_to_number(ctx, 0); y = duk_to_number(ctx, 1);
    }
    if (!js_canvas_transform_point(ctx, &x, &y)) { duk_push_false(ctx); return 1; }
    duk_push_this(ctx); duk_get_prop_string(ctx, -1, "lineWidth");
    half = duk_get_number_default(ctx, -1, 1.0) * 0.5;
    duk_pop_2(ctx);
    if (!isfinite(half) || half <= 0.0) half = 0.5;
    js_canvas_get_transform(ctx, m);
    scale = sqrt(fabs(m[0] * m[3] - m[1] * m[2]));
    if (scale < 1.0e-6) scale = 1.0;
    half *= scale;
    {
        int i;
        for (i = 0; i < n->canvas_path_count;) {
            int end = js_canvas_path_subpath_end(n, i), j;
            if (end - i >= 2) for (j = i; j < end; j++) {
                int k = (j + 1 < end) ? j + 1 : i;
                if (js_canvas_seg_dist(x, y, n->canvas_path[j].x, n->canvas_path[j].y,
                                       n->canvas_path[k].x, n->canvas_path[k].y) <= half) {
                    duk_push_true(ctx); return 1;
                }
            }
            i = end;
        }
    }
    duk_push_false(ctx);
    return 1;
}

/* reset(): back to the default drawing state (the spec's "reset the
 * rendering context"), including the path and the clip region. */
static duk_ret_t js_canvas_reset(duk_context *ctx) {
    CwvNode *n = js_canvas_node(ctx, NULL);
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_canvas_context_index(ctx);
    duk_push_this(ctx);
    duk_push_string(ctx, "#000000"); duk_put_prop_string(ctx, -2, "fillStyle");
    duk_push_string(ctx, "#000000"); duk_put_prop_string(ctx, -2, "strokeStyle");
    duk_push_string(ctx, "10px sans-serif"); duk_put_prop_string(ctx, -2, "font");
    duk_push_string(ctx, "start"); duk_put_prop_string(ctx, -2, "textAlign");
    duk_push_string(ctx, "alphabetic"); duk_put_prop_string(ctx, -2, "textBaseline");
    duk_push_string(ctx, "ltr"); duk_put_prop_string(ctx, -2, "direction");
    duk_push_number(ctx, 1.0); duk_put_prop_string(ctx, -2, "globalAlpha");
    duk_push_string(ctx, "source-over"); duk_put_prop_string(ctx, -2, "globalCompositeOperation");
    duk_push_number(ctx, 1.0); duk_put_prop_string(ctx, -2, "lineWidth");
    duk_push_string(ctx, "butt"); duk_put_prop_string(ctx, -2, "lineCap");
    duk_push_string(ctx, "miter"); duk_put_prop_string(ctx, -2, "lineJoin");
    duk_push_number(ctx, 10.0); duk_put_prop_string(ctx, -2, "miterLimit");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "lineDashOffset");
    duk_push_boolean(ctx, 1); duk_put_prop_string(ctx, -2, "imageSmoothingEnabled");
    duk_push_string(ctx, "low"); duk_put_prop_string(ctx, -2, "imageSmoothingQuality");
    duk_push_string(ctx, "rgba(0,0,0,0)"); duk_put_prop_string(ctx, -2, "shadowColor");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "shadowBlur");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "shadowOffsetX");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "shadowOffsetY");
    duk_push_string(ctx, "none"); duk_put_prop_string(ctx, -2, "filter");
    duk_push_string(ctx, "ltr"); duk_put_prop_string(ctx, -2, "direction");
    duk_push_string(ctx, "0px"); duk_put_prop_string(ctx, -2, "letterSpacing");
    duk_push_string(ctx, "0px"); duk_put_prop_string(ctx, -2, "wordSpacing");
    duk_push_string(ctx, "auto"); duk_put_prop_string(ctx, -2, "fontKerning");
    duk_push_string(ctx, "normal"); duk_put_prop_string(ctx, -2, "fontStretch");
    duk_push_string(ctx, "normal"); duk_put_prop_string(ctx, -2, "fontVariantCaps");
    duk_push_string(ctx, "auto"); duk_put_prop_string(ctx, -2, "textRendering");
    duk_push_string(ctx, "rgba(0,0,0,0)"); duk_put_prop_string(ctx, -2, "shadowColor");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "shadowBlur");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "shadowOffsetX");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "shadowOffsetY");
    duk_push_string(ctx, "none"); duk_put_prop_string(ctx, -2, "filter");
    duk_push_boolean(ctx, 1); duk_put_prop_string(ctx, -2, "imageSmoothingEnabled");
    duk_push_string(ctx, "low"); duk_put_prop_string(ctx, -2, "imageSmoothingQuality");
    duk_push_string(ctx, "0px"); duk_put_prop_string(ctx, -2, "letterSpacing");
    duk_push_string(ctx, "0px"); duk_put_prop_string(ctx, -2, "wordSpacing");
    duk_push_array(ctx); duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("canvas_line_dash"));
    { const double identity[6] = {1.0,0.0,0.0,1.0,0.0,0.0};
      duk_push_array(ctx);
      for (int ti=0; ti<6; ti++) { duk_push_number(ctx, identity[ti]); duk_put_prop_index(ctx, -2, (duk_uarridx_t)ti); }
      duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("canvas_transform")); }
    duk_pop(ctx);
    if (n) {
        n->canvas_path_count = 0;
        n->canvas_path_has_current = 0;
        n->canvas_path_start_x = n->canvas_path_start_y = 0.0;
        n->canvas_path_x = n->canvas_path_y = 0.0;
    }
    if (r && idx >= 0 && idx < r->node_count) {
        CwvNode *node = &r->nodes[idx];
        if (node->canvas_clip_mask) { free(node->canvas_clip_mask); node->canvas_clip_mask = NULL; }
    }
    return 0;
}

static duk_ret_t js_canvas_create_conic_gradient(duk_context *ctx) {
    double start = duk_to_number(ctx, 0);
    double x = duk_to_number(ctx, 1), y = duk_to_number(ctx, 2);
    if (!isfinite(start) || !isfinite(x) || !isfinite(y)) return DUK_RET_RANGE_ERROR;
    duk_push_object(ctx);
    duk_push_string(ctx, "conic"); duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("kind"));
    duk_push_array(ctx);
    duk_push_number(ctx, start); duk_put_prop_index(ctx, -2, 0);
    duk_push_number(ctx, x);     duk_put_prop_index(ctx, -2, 1);
    duk_push_number(ctx, y);     duk_put_prop_index(ctx, -2, 2);
    duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("coords"));
    duk_push_array(ctx); duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("stops"));
    duk_push_c_function(ctx, js_canvas_gradient_add_color_stop, 2);
    duk_put_prop_string(ctx, -2, "addColorStop");
    return 1;
}

/* (96) Chrome parity stragglers.  These three exist on every real
 * CanvasRenderingContext2D; pages feature-detect them (Piskel, Excalidraw and
 * most canvas frameworks do), and a missing method makes them fall back to a
 * different rendering path. */
static duk_ret_t js_canvas_get_context_attributes(duk_context *ctx) {
    duk_push_object(ctx);
    duk_push_boolean(ctx, 1); duk_put_prop_string(ctx, -2, "alpha");
    duk_push_boolean(ctx, 0); duk_put_prop_string(ctx, -2, "desynchronized");
    duk_push_boolean(ctx, 0); duk_put_prop_string(ctx, -2, "willReadFrequently");
    duk_push_string(ctx, "default"); duk_put_prop_string(ctx, -2, "colorSpace");
    return 1;
}

static duk_ret_t js_canvas_is_context_lost(duk_context *ctx) {
    (void)ctx;
    duk_push_false(ctx);
    return 1;
}

/* Accessibility-only in browsers (rings the focused control inside the
 * canvas); there is no focus ring to draw here, so accepting the call and
 * doing nothing is the correct behaviour rather than throwing. */
static duk_ret_t js_canvas_draw_focus_if_needed(duk_context *ctx) {
    (void)ctx;
    duk_push_undefined(ctx);
    return 1;
}

static const JsFn JS_CANVAS_METHODS[] = {
    { "drawImage", js_canvas_draw_image },
    { "createPattern", js_canvas_create_pattern },
    { "createImageData", js_canvas_create_image_data },
    { "getImageData", js_canvas_get_image_data },
    { "putImageData", js_canvas_put_image_data },
    { "createLinearGradient", js_canvas_create_linear_gradient },
    { "createRadialGradient", js_canvas_create_radial_gradient },
    { "fillText", js_canvas_fill_text },
    { "strokeText", js_canvas_stroke_text },
    { "measureText", js_canvas_measure_text },
    { "beginPath", js_canvas_begin_path },
    { "moveTo", js_canvas_move_to },
    { "lineTo", js_canvas_line_to },
    { "closePath", js_canvas_close_path },
    { "rect", js_canvas_rect },
    { "save", js_canvas_save },
    { "restore", js_canvas_restore },
    { "translate", js_canvas_translate },
    { "rotate", js_canvas_rotate },
    { "scale", js_canvas_scale },
    { "transform", js_canvas_transform },
    { "setTransform", js_canvas_set_transform_method },
    { "resetTransform", js_canvas_reset_transform },
    { "getTransform", js_canvas_get_transform_method },
    { "quadraticCurveTo", js_canvas_quadratic_curve_to },
    { "bezierCurveTo", js_canvas_bezier_curve_to },
    { "arc", js_canvas_arc },
    { "arcTo", js_canvas_arc_to },
    { "roundRect", js_canvas_round_rect },
    { "isPointInPath", js_canvas_is_point_in_path },
    { "isPointInStroke", js_canvas_is_point_in_stroke },
    { "reset", js_canvas_reset },
    { "createConicGradient", js_canvas_create_conic_gradient },
    { "ellipse", js_canvas_ellipse },
    { "fill", js_canvas_fill },
    { "stroke", js_canvas_stroke },
    { "clip", js_canvas_clip },
    { "setLineDash", js_canvas_set_line_dash },
    { "getLineDash", js_canvas_get_line_dash },
    { "fillRect", js_canvas_fill_rect },
    { "strokeRect", js_canvas_stroke_rect },
    { "clearRect", js_canvas_clear_rect },
    { "getContextAttributes", js_canvas_get_context_attributes },
    { "isContextLost", js_canvas_is_context_lost },
    { "drawFocusIfNeeded", js_canvas_draw_focus_if_needed }
};

/* (131) el.width / el.height.
 *
 * Chrome answers this for every element, and libraries depend on it: an
 * <img> reports its INTRINSIC size once decoded (0 before that, never
 * undefined), and anything else reports its laid-out box.  Returning
 * undefined for an <img> was worse than returning 0 - `img.width` in
 * arithmetic became NaN, and GameMaker's texture-page setup divides by it,
 * so every sprite UV came out NaN and the frame rendered black. */
static duk_ret_t js_prop_canvas_width_get(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    if (!r || idx < 0 || idx >= r->node_count) { duk_push_int(ctx, 0); return 1; }
    if (r->nodes[idx].is_canvas) { duk_push_int(ctx, r->nodes[idx].canvas_width); return 1; }
    if (r->nodes[idx].image) { duk_push_int(ctx, cwv_tex_width(r->nodes[idx].image)); return 1; }
    duk_push_int(ctx, (int)(r->nodes[idx].w + 0.5f));
    return 1;
}

static duk_ret_t js_prop_canvas_height_get(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    if (!r || idx < 0 || idx >= r->node_count) { duk_push_int(ctx, 0); return 1; }
    if (r->nodes[idx].is_canvas) { duk_push_int(ctx, r->nodes[idx].canvas_height); return 1; }
    if (r->nodes[idx].image) { duk_push_int(ctx, cwv_tex_height(r->nodes[idx].image)); return 1; }
    duk_push_int(ctx, (int)(r->nodes[idx].h + 0.5f));
    return 1;
}

static void js_canvas_resize(duk_context *ctx, CwvNode *n, int node_index,
                             int width, int height) {
    unsigned char *pixels;
    size_t count;
    char stash_key[40];
    if (!n || !n->is_canvas) return;
    if (width < 1) width = 1;
    if (width > cwv_css_canvas_max_width()) width = cwv_css_canvas_max_width();
    if (height < 1) height = 1;
    if (height > cwv_css_canvas_max_height()) height = cwv_css_canvas_max_height();
    /* Assigning either HTML canvas dimension resets the bitmap and context,
     * even when the assigned number equals the current value. */
    if (n->canvas_texture) { cwv_tex_free(n->canvas_texture); n->canvas_texture = NULL; }
    free(n->canvas_pixels); n->canvas_pixels = NULL;
    n->canvas_clip_mask = NULL;
    n->canvas_width = width; n->canvas_height = height;
    n->w = (float)width; n->h = (float)height;
    n->canvas_dirty = 1;
    n->canvas_path_count = 0; n->canvas_path_has_current = 0;
    count = (size_t)width * (size_t)height;
    pixels = (unsigned char *)calloc(count, 4u);
    if (pixels) n->canvas_pixels = pixels;
    if (ctx && node_index >= 0) {
        snprintf(stash_key, sizeof(stash_key), "cwv.canvas.context.%d", node_index);
        duk_push_global_stash(ctx);
        duk_get_prop_string(ctx, -1, stash_key);
        if (duk_is_object(ctx, -1)) {
            duk_del_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("canvas_clip_mask"));
            duk_push_string(ctx, "#000000");
            duk_put_prop_string(ctx, -2, "fillStyle");
            duk_push_string(ctx, "10px sans-serif"); duk_put_prop_string(ctx, -2, "font");
            duk_push_string(ctx, "start"); duk_put_prop_string(ctx, -2, "textAlign");
            duk_push_string(ctx, "alphabetic"); duk_put_prop_string(ctx, -2, "textBaseline");
            duk_push_number(ctx, 1.0);
            duk_put_prop_string(ctx, -2, "globalAlpha");
            duk_push_string(ctx, "#000000");
            duk_put_prop_string(ctx, -2, "strokeStyle");
            duk_push_number(ctx, 1.0);
            duk_put_prop_string(ctx, -2, "lineWidth");
            duk_push_string(ctx, "butt"); duk_put_prop_string(ctx, -2, "lineCap");
            duk_push_string(ctx, "miter"); duk_put_prop_string(ctx, -2, "lineJoin");
            duk_push_number(ctx, 10.0); duk_put_prop_string(ctx, -2, "miterLimit");
            duk_push_number(ctx, 0.0);
            duk_put_prop_string(ctx, -2, "lineDashOffset");
            duk_push_array(ctx);
            duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("canvas_line_dash"));
            { const double identity[6] = {1.0,0.0,0.0,1.0,0.0,0.0}; int ti;
              duk_push_array(ctx);
              for (ti=0;ti<6;ti++) { duk_push_number(ctx,identity[ti]); duk_put_prop_index(ctx,-2,(duk_uarridx_t)ti); }
              duk_put_prop_string(ctx,-2,DUK_HIDDEN_SYMBOL("canvas_transform")); }
            duk_push_array(ctx);
            duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("canvas_state_stack"));
        }
        duk_pop_2(ctx);
    }
}

static duk_ret_t js_prop_canvas_width_set(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    if (!r || idx < 0 || idx >= r->node_count) return 0;
    if (r->nodes[idx].is_canvas) {
        js_canvas_resize(ctx, &r->nodes[idx], idx,
                         duk_to_int(ctx, 0), r->nodes[idx].canvas_height);
    } else {
        /* Chrome elements accept width/height as ordinary properties, and
         * GameMaker depends on that: it makes its surfaces and texture pages
         * with document.createElement("surf") / ("texture") and then reads
         * .width back to size UVs.  Dropping the write made those read 0,
         * which turned every surface UV into NaN. */
        r->nodes[idx].w = (float)duk_to_number(ctx, 0);
        r->nodes[idx].has_w = 1;
    }
    return 0;
}

static duk_ret_t js_prop_canvas_height_set(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    if (!r || idx < 0 || idx >= r->node_count) return 0;
    if (r->nodes[idx].is_canvas) {
        js_canvas_resize(ctx, &r->nodes[idx], idx,
                         r->nodes[idx].canvas_width, duk_to_int(ctx, 0));
    } else {
        r->nodes[idx].h = (float)duk_to_number(ctx, 0);
    }
    return 0;
}

/* (105) getBoundingClientRect().
 *
 * Games and canvas apps call this to convert a click into local coordinates
 * (GameMaker's start-up does it on the canvas before anything else runs).
 * The node already carries its laid-out box, so this is a projection, not new
 * layout: left/top are document coordinates minus the current scroll. */
/* (105) getAttribute / setAttribute / removeAttribute.
 *
 * Elements had no attribute API at all, so `el.setAttribute("width", 320)` -
 * how the GameMaker runtime sizes its canvases - threw.  Attributes are
 * stored on the node so they survive and are readable back; they do not
 * re-run CSS (that is a separate, larger piece of work). */
/* (107) Call obj[name] if it is a function.  `obj_idx` is a stack index.
 * Used for the load/error callbacks a dynamically inserted element fires. */
static void js_call_handler(CwvRenderer *r, int obj_idx, const char *name) {
    duk_context *ctx = r->js->ctx;
    duk_dup(ctx, obj_idx);
    duk_get_prop_string(ctx, -1, name);
    if (duk_is_function(ctx, -1)) {
        duk_dup(ctx, -2);                  /* this = the element */
        if (duk_pcall(ctx, 1) != DUK_EXEC_SUCCESS) {
            char where[64];
            snprintf(where, sizeof(where), "%s handler", name);
            js_report_error(r, where);
            duk_pop(ctx);
        } else {
            duk_pop(ctx);
        }
    } else {
        duk_pop(ctx);
    }
    duk_pop(ctx);
}

/* (106) appendChild / removeChild.
 *
 * The node array is paint order and layout is computed at parse time, so
 * appendChild does two things: clear `detached` (the node starts painting
 * again) and give the node a box.  A created canvas covers the viewport,
 * which is what a canvas game expects from `document.body.appendChild(canvas)`
 * and is the only geometry that makes sense before the game sets CSS.
 *
 * A created node is already last in the array, so it paints on top without
 * being moved - which matters, because moving it would invalidate the node
 * index every JS wrapper is holding. */
/* (106) new Image() and img.src.
 *
 * The runtime builds its texture pages and sprite sheets this way, then waits
 * for onload.  The engine's image loader is synchronous, so src= loads the
 * texture immediately and fires onload before the assignment returns - the
 * callback still runs, which is what the caller depends on. */
static duk_ret_t js_img_src_get(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    if (r && idx >= 0 && idx < r->node_count) {
        duk_push_string(ctx, r->nodes[idx].src);
        return 1;
    }
    duk_push_string(ctx, "");
    return 1;
}

static duk_ret_t js_img_src_set(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    const char *url = duk_safe_to_string(ctx, 0);
    if (r && idx >= 0 && idx < r->node_count && url && *url) {
        CwvNode *n = &r->nodes[idx];
        int slot = r->js->img_pending_count;
        int room = slot < (int)(sizeof(r->js->img_pending) /
                                sizeof(r->js->img_pending[0]));
        if (!strcmp(n->tag, "img")) {
            if (cwv_node_load_image(r, idx, url) == 0 && room) {
                r->js->img_pending[slot] = idx;
                snprintf(r->js->img_pending_type[slot],
                         sizeof(r->js->img_pending_type[slot]), "onload");
                r->js->img_pending_count++;
            } else if (room) {
                r->js->img_pending[slot] = idx;
                snprintf(r->js->img_pending_type[slot],
                         sizeof(r->js->img_pending_type[slot]), "onerror");
                r->js->img_pending_count++;
                if (r->js) {   /* (110) a silent image failure stalls a loader */
                    char note[VW_CONSOLE_LINE];
                    snprintf(note, sizeof(note), "img FAILED: %.180s", url);
                    js_console_add(r->js, "hint", note);
                }
            }
        } else if (room) {
            /* (109) <audio>/<video>/<source>: the loader only needs to know
             * the file is there before it counts the asset as ready.  Trying
             * to decode these as images was why sound assets never finished. */
            char resolved[1200];
            unsigned char *data = NULL;
            size_t size = 0;
            int found;
            resolve_url(r->base_url, url, resolved, sizeof(resolved));
            found = load_resource(r, resolved, &data, &size) == 0 && data != NULL;
            free(data);
            r->js->img_pending[slot] = idx;
            snprintf(r->js->img_pending_type[slot],
                     sizeof(r->js->img_pending_type[slot]),
                     found ? "oncanplaythrough" : "onerror");
            r->js->img_pending_count++;
            {
                char note[VW_CONSOLE_LINE];
                snprintf(note, sizeof(note), "<%s> src %s: %.160s", n->tag,
                         found ? "ready" : "MISSING", resolved);
                js_console_add(r->js, "hint", note);
            }
        }
    }
    return 0;
}

static duk_ret_t js_img_natural_get(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    const char *which = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "";
    int value = 0;
    if (r && idx >= 0 && idx < r->node_count && r->nodes[idx].image) {
        value = (which && which[0] == 'h') ? cwv_tex_height(r->nodes[idx].image)
                                           : cwv_tex_width(r->nodes[idx].image);
    }
    duk_push_int(ctx, value);
    return 1;
}

/* new Image([w[, h]]) - a detached <img> node with a working src */
static duk_ret_t js_image_ctor(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx;
    CwvNode *n;
    if (!r || r->node_count >= VW_MAX_NODES) { duk_push_null(ctx); return 1; }
    idx = r->node_count++;
    n = &r->nodes[idx];
    memset(n, 0, sizeof(*n));
    snprintf(n->tag, sizeof(n->tag), "img");
    n->detached = 1;
    n->is_image = 1;
    n->font_size = 16.0f;
    n->color = 0xFF000000u;
    if (duk_get_top(ctx) > 0 && duk_is_number(ctx, 0))
        n->w = (float)duk_get_number(ctx, 0);
    if (duk_get_top(ctx) > 1 && duk_is_number(ctx, 1))
        n->h = (float)duk_get_number(ctx, 1);
    js_push_element(ctx, idx);
    return 1;
}

/* (107) parentNode / nextSibling / previousSibling.
 *
 * The flat node array keeps nesting as a `depth` number, not parent pointers,
 * so the parent is the nearest earlier box one level up - which is exactly how
 * the parser emitted it.  A runtime that walks up from an element to insert a
 * dialog or overlay needs this.  Siblings are resolved within the same parent. */
static duk_ret_t js_el_parent_node(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    int i;
    if (r && idx >= 0 && idx < r->node_count) {
        int depth = r->nodes[idx].depth;
        for (i = idx - 1; i >= 0; i--) {
            if (r->nodes[i].is_box && r->nodes[i].depth == depth - 1) {
                js_push_element(ctx, i);
                return 1;
            }
        }
        /* top-level element: its parent is the document body */
        duk_push_global_object(ctx);
        duk_get_prop_string(ctx, -1, "document");
        duk_get_prop_string(ctx, -1, "body");
        duk_remove(ctx, -3);
        duk_remove(ctx, -2);
        return 1;
    }
    duk_push_null(ctx);
    return 1;
}

static duk_ret_t js_el_sibling(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    const char *which = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "";
    int step = (which && which[0] == 'p') ? -1 : 1;
    int i;
    if (r && idx >= 0 && idx < r->node_count) {
        int depth = r->nodes[idx].depth;
        for (i = idx + step; i >= 0 && i < r->node_count; i += step) {
            if (r->nodes[i].depth < depth) break;      /* left the parent */
            if (r->nodes[i].is_box && r->nodes[i].depth == depth) {
                js_push_element(ctx, i);
                return 1;
            }
        }
    }
    duk_push_null(ctx);
    return 1;
}

static duk_ret_t js_el_append_child(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int parent_idx = js_this_element(ctx);
    int child_idx = js_this_element_arg(ctx, 0);
    if (!r || parent_idx < 0 || parent_idx >= r->node_count ||
        child_idx < 0 || child_idx >= r->node_count) {
        duk_push_null(ctx);
        return 1;
    }
    {
        CwvNode *parent = &r->nodes[parent_idx];
        CwvNode *c = &r->nodes[child_idx];
        c->detached = 0;
        c->depth = parent->depth + 1;
        if (c->is_canvas) {
            float vw = (float)r->width;
            float vh = (float)r->height;
            float cw = (float)(c->canvas_width > 0 ? c->canvas_width : 1);
            float ch = (float)(c->canvas_height > 0 ? c->canvas_height : 1);
            /* fit the canvas to the viewport without distorting it */
            float scale = 1.0f;
            if (cw > vw) scale = vw / cw;
            if (ch * scale > vh) scale = vh / ch;
            c->x = (vw - cw * scale) * 0.5f;
            c->y = (vh - ch * scale) * 0.5f;
            c->w = cw * scale;
            c->h = ch * scale;
        } else {
            c->x = 0.0f;
            c->y = 0.0f;
        }

        /* (107) A <script src> appended at runtime is how the GameMaker
         * runtime loads its sound data: it sets src, appends, and waits for
         * onload to count the asset as done.  Without this the loader waits
         * forever.  Load, run, then fire the callback. */
        if (!strcmp(c->tag, "script")) {
            char note[VW_CONSOLE_LINE];
            snprintf(note, sizeof(note), "appendChild <script> src='%.160s'",
                     c->src[0] ? c->src : "(none)");
            js_console_add(r->js, "hint", note);
        }
        if (!strcmp(c->tag, "script") && c->src[0]) {
            char url[1200];
            unsigned char *data = NULL;
            size_t size = 0;
            char origin[128];
            resolve_url(r->base_url, c->src, url, sizeof(url));
            snprintf(origin, sizeof(origin), "<script %.80s>", c->src);
            if (load_resource(r, url, &data, &size) == 0 && data) {
                char note[VW_CONSOLE_LINE];
                data[size] = 0;
                js_run_source(r, (const char *)data, origin);
                free(data);
                /* (108) name every dynamic script in the console: a loader
                 * that stalls on one silent asset is otherwise invisible. */
                snprintf(note, sizeof(note), "dynamic script loaded: %.200s", url);
                js_console_add(r->js, "hint", note);
                js_call_handler(r, 0, "onload");
            } else {
                char note[VW_CONSOLE_LINE];
                snprintf(note, sizeof(note), "dynamic script FAILED: %.200s", url);
                js_console_add(r->js, "hint", note);
                js_call_handler(r, 0, "onerror");
            }
        }
    }
    duk_dup(ctx, 0);           /* appendChild returns the child */
    return 1;
}

/* (107) insertBefore(newNode, refNode).  The flat node array carries paint
 * order, not sibling order, so this places the node the same way appendChild
 * does (un-detach + give it a box).  Sibling order inside a container is not
 * modelled yet; a game's loader only needs the element to exist and paint. */
static duk_ret_t js_el_insert_before(duk_context *ctx) {
    return js_el_append_child(ctx);
}

static duk_ret_t js_el_remove_child(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int child_idx = js_this_element_arg(ctx, 0);
    if (r && child_idx >= 0 && child_idx < r->node_count) {
        r->nodes[child_idx].detached = 1;   /* stop painting; slot is reused */
    }
    duk_dup(ctx, 0);
    return 1;
}

static duk_ret_t js_el_set_attribute(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    const char *name = duk_safe_to_string(ctx, 0);
    const char *value = duk_safe_to_string(ctx, 1);
    if (r && idx >= 0 && idx < r->node_count && name) {
        CwvNode *n = &r->nodes[idx];
        /* width/height on a canvas are real properties, not decoration */
        if (!strcmp(name, "width") && n->is_canvas) {
            n->canvas_width = atoi(value ? value : "0");
            n->canvas_dirty = 1;
        } else if (!strcmp(name, "height") && n->is_canvas) {
            n->canvas_height = atoi(value ? value : "0");
            n->canvas_dirty = 1;
        } else if (!strcmp(name, "src")) {
            snprintf(n->src, sizeof(n->src), "%s", value ? value : "");
        } else if (!strcmp(name, "id")) {
            /* (107) an element created at runtime is found by id: the runtime
             * sets ids and then looks them up, and an unstored id made
             * getElementById return null. */
            snprintf(n->id, sizeof(n->id), "%s", value ? value : "");
        } else if (!strcmp(name, "class")) {
            snprintf(n->cls, sizeof(n->cls), "%s", value ? value : "");
        }
    }
    return 0;
}

static duk_ret_t js_el_get_attribute(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    const char *name = duk_safe_to_string(ctx, 0);
    if (r && idx >= 0 && idx < r->node_count && name) {
        CwvNode *n = &r->nodes[idx];
        if (!strcmp(name, "width") && n->is_canvas) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%d", n->canvas_width);
            duk_push_string(ctx, buf);
            return 1;
        }
        if (!strcmp(name, "height") && n->is_canvas) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%d", n->canvas_height);
            duk_push_string(ctx, buf);
            return 1;
        }
        if (!strcmp(name, "src") && n->src[0]) {
            duk_push_string(ctx, n->src);
            return 1;
        }
        if (!strcmp(name, "id") && n->id[0]) {
            duk_push_string(ctx, n->id);
            return 1;
        }
    }
    duk_push_null(ctx);
    return 1;
}

static duk_ret_t js_el_remove_attribute(duk_context *ctx) {
    (void)ctx;
    return 0;
}

static duk_ret_t js_el_get_bounding_client_rect(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    if (r && idx >= 0 && idx < r->node_count) {
        CwvNode *n = &r->nodes[idx];
        float z = r->zoom > 0.01f ? r->zoom : 1.0f;
        x = n->x * z - r->scroll_x;
        y = n->y * z - r->scroll_y;
        w = n->w * z;
        h = n->h * z;
    }
    duk_push_object(ctx);
    duk_push_number(ctx, (double)x);              duk_put_prop_string(ctx, -2, "left");
    duk_push_number(ctx, (double)y);              duk_put_prop_string(ctx, -2, "top");
    duk_push_number(ctx, (double)(x + w));        duk_put_prop_string(ctx, -2, "right");
    duk_push_number(ctx, (double)(y + h));        duk_put_prop_string(ctx, -2, "bottom");
    duk_push_number(ctx, (double)w);              duk_put_prop_string(ctx, -2, "width");
    duk_push_number(ctx, (double)h);              duk_put_prop_string(ctx, -2, "height");
    duk_push_number(ctx, (double)x);              duk_put_prop_string(ctx, -2, "x");
    duk_push_number(ctx, (double)y);              duk_put_prop_string(ctx, -2, "y");
    return 1;
}


/* (123) WebGL call recorder.
 *
 * A GameMaker HTML5 export registers its texture pages and surfaces through
 * the GL object and draws sprites through it, so without a GL context the
 * sprite store stays empty and the canvas shows nothing but its background.
 * Implementing GL is a large job, so measure it first: this hands the page a
 * context object that answers plausibly, records every call, and draws
 * nothing.  The recorded surface is the exact list of what a real
 * implementation has to cover.
 *
 * Enabled only by the beta-enable-webgl cwv-arg, and it never claims to have
 * rendered anything: the canvas stays as it was. */

#define CWV_GL_MAX_CALLS 128
#define CWV_GL_MAX_SHADERS 4
#define CWV_GL_SHADER_CHARS 1200

static char g_gl_calls[CWV_GL_MAX_CALLS][48];
static unsigned long g_gl_call_counts[CWV_GL_MAX_CALLS];
static int g_gl_call_count;
static char g_gl_shaders[CWV_GL_MAX_SHADERS][CWV_GL_SHADER_CHARS];
static int g_gl_shader_count;
/* (124) which program the page is using, and which canvas the context draws
 * into, so uniforms reach the right program and the canvas gets re-uploaded. */
static int g_gl_current_program;
static int g_gl_canvas_node = -1;

static void gl_mark_canvas_dirty(CwvRenderer *r) {
    if (r && g_gl_canvas_node >= 0 && g_gl_canvas_node < r->node_count)
        r->nodes[g_gl_canvas_node].canvas_dirty = 1;
}

static void gl_record(CwvRenderer *r, const char *name) {
    int i;
    if (!name) return;
    for (i = 0; i < g_gl_call_count; i++) {
        if (strcmp(g_gl_calls[i], name) == 0) { g_gl_call_counts[i]++; return; }
    }
    if (g_gl_call_count >= CWV_GL_MAX_CALLS) return;
    snprintf(g_gl_calls[g_gl_call_count], sizeof(g_gl_calls[0]), "%s", name);
    g_gl_call_counts[g_gl_call_count] = 1;
    g_gl_call_count++;
    /* First use of a method: log it now.  The console then reads as the
     * ordered list of what the export needs, which is the whole point. */
    if (r && r->js) {
        char line[VW_CONSOLE_LINE];
        snprintf(line, sizeof(line), "webgl probe: %s()", name);
        js_console_add(r->js, "hint", line);
    }
}

/* (124) GL objects must be real JS objects, not numbers: the runner stores its
 * own bookkeeping on them (`program._bP1 = []` and friends), and a property
 * assigned to a number is silently dropped, which surfaces later as
 * "cannot read property 'push' of undefined".  So a handle is an object with
 * the native id inside it. */
static void gl_push_handle(duk_context *ctx, int id, const char *kind) {
    duk_push_object(ctx);
    duk_push_int(ctx, id);
    duk_put_prop_string(ctx, -2, "\xff""id");
    duk_push_string(ctx, kind);
    duk_put_prop_string(ctx, -2, "\xff""kind");
}

static int gl_handle_id(duk_context *ctx, duk_idx_t idx) {
    if (duk_is_object(ctx, idx)) {
        int id = -1;
        if (duk_get_prop_string(ctx, idx, "\xff""id"))
            id = duk_to_int(ctx, -1);
        duk_pop(ctx);
        return id;
    }
    if (duk_is_number(ctx, idx)) return duk_to_int(ctx, idx);
    return -1;
}

/* (130) texImage2D source pixels.
 *
 * GameMaker HTML5 uploads every texture page with the DOM form
 *   texImage2D(target, level, internalformat, format, type, source)
 * where `source` is an Image element (or a canvas) whose bitmap this engine
 * has already decoded.  The 9-argument typed-array form was the only one
 * handled, so those pages created a texture with no pixels: the rasteriser
 * sampled nothing, fell back to the vertex colour, and the frame came out as
 * untextured white on black.  Every export of this kind uploads pages this
 * way, so this belongs in the engine, not in a fixture patch.
 *
 * The pixels come back through the same readback seam drawImage uses, which
 * every port already implements. */
static int gl_source_rgba(duk_context *ctx, duk_idx_t idx, int *out_w,
                          int *out_h, unsigned char **out_pixels) {
    CwvRenderer *r = js_get_renderer(ctx);
    int node_idx = -1, w = 0, h = 0;
    unsigned char *pixels = NULL;
    *out_w = 0;
    *out_h = 0;
    *out_pixels = NULL;
    if (!r || !duk_is_object(ctx, idx)) return 0;
    if (!duk_get_prop_string(ctx, idx, DUK_HIDDEN_SYMBOL("idx"))) {
        duk_pop(ctx);
        return 0;
    }
    node_idx = duk_get_int_default(ctx, -1, -1);
    duk_pop(ctx);
    if (node_idx < 0 || node_idx >= r->node_count) return 0;
    {
        CwvNode *n = &r->nodes[node_idx];
        if (n->is_canvas && n->canvas_pixels &&
            n->canvas_width > 0 && n->canvas_height > 0) {
            size_t bytes;
            w = n->canvas_width;
            h = n->canvas_height;
            if ((size_t)w * (size_t)h > (size_t)4096u * (size_t)4096u) return 0;
            bytes = (size_t)w * (size_t)h * 4u;
            pixels = (unsigned char *)malloc(bytes);
            if (!pixels) return 0;
            memcpy(pixels, n->canvas_pixels, bytes);
        } else if (n->is_image && n->image) {
            w = cwv_tex_width(n->image);
            h = cwv_tex_height(n->image);
            if (w <= 0 || h <= 0) return 0;
            /* Bounded: a texture page is at most a few thousand pixels a
             * side; anything larger is a decode failure, not a page. */
            if ((size_t)w * (size_t)h > (size_t)4096u * (size_t)4096u) return 0;
            pixels = (unsigned char *)malloc((size_t)w * (size_t)h * 4u);
            if (!pixels) return 0;
            if (!cwv_tex_read_rgba_buffer(n->image, pixels, w, h)) {
                free(pixels);
                return 0;
            }
        } else {
            return 0;
        }
    }
    *out_w = w;
    *out_h = h;
    *out_pixels = pixels;
    return 1;
}

/* One C function backs every method; the name lives on the function object so
 * the dispatch table stays a plain list of strings. */
static duk_ret_t js_gl_method(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    const char *name = "";
    int nargs = duk_get_top(ctx);

    duk_push_current_function(ctx);
    if (duk_get_prop_string(ctx, -1, "\xff""cwvName"))
        name = duk_get_string(ctx, -1);
    duk_pop_2(ctx);
    if (!name) name = "";

    /* Re-target when a different context calls: the page may own several. */
    duk_push_this(ctx);
    if (duk_is_object(ctx, -1) && duk_get_prop_string(ctx, -1, "\xff""node")) {
        int node = duk_to_int(ctx, -1);
        if (node >= 0 && node < r->node_count && node != g_gl_canvas_node) {
            g_gl_canvas_node = node;
            if (r->nodes[node].canvas_pixels)
                cwv_gl_target_canvas(r->nodes[node].canvas_pixels,
                                     r->nodes[node].canvas_width,
                                     r->nodes[node].canvas_height);
        }
    }
    duk_pop_2(ctx);

    gl_record(r, name);

    /* shaderSource(shader, source): keep the sources, they define the feature
     * set a real implementation has to support. */
    if (strcmp(name, "shaderSource") == 0 && nargs >= 2 &&
        g_gl_shader_count < CWV_GL_MAX_SHADERS) {
        const char *src = duk_is_string(ctx, 1) ? duk_get_string(ctx, 1) : "";
        if (src && *src) {
            snprintf(g_gl_shaders[g_gl_shader_count],
                     sizeof(g_gl_shaders[0]), "%.*s",
                     CWV_GL_SHADER_CHARS - 1, src);
            g_gl_shader_count++;
            if (r && r->js) {
                char line[VW_CONSOLE_LINE];
                snprintf(line, sizeof(line), "webgl probe: shader %d: %.180s",
                         g_gl_shader_count - 1, src);
                js_console_add(r->js, "hint", line);
            }
        }
    }

    /* ---- (124) the implemented subset, straight into cwv_gl -------------- */
    if (cwv_gl_quality() > 0) {
        if (strcmp(name, "createTexture") == 0) {
            gl_push_handle(ctx, cwv_gl_tex_create(), "texture"); return 1; }
        if (strcmp(name, "bindTexture") == 0) {
            cwv_gl_bind_texture(0, gl_handle_id(ctx, 1)); return 1; }
        if (strcmp(name, "texImage2D") == 0) {
            /* Two forms reach here:
             *   9 arguments - pixels last, either a typed array or null (the
             *                 render-target texture the runner creates empty);
             *   6 arguments - DOM form, last argument is an Image or canvas.
             * Both are used by a GameMaker export: pages come through the DOM
             * form, surfaces through the null 9-argument form. */
            int bound = cwv_gl_bound_texture(0);
            if (nargs >= 9) {
                const unsigned char *pix = NULL;
                duk_size_t len = 0;
                if (duk_is_buffer_data(ctx, 8)) {
                    pix = (const unsigned char *)duk_get_buffer_data(ctx, 8, &len);
                    cwv_gl_tex_upload(bound, duk_to_int(ctx, 3),
                                      duk_to_int(ctx, 4), pix);
                } else if (duk_is_object(ctx, 8)) {
                    int w = 0, h = 0;
                    unsigned char *pixels = NULL;
                    if (gl_source_rgba(ctx, 8, &w, &h, &pixels)) {
                        cwv_gl_tex_upload(bound, w, h, pixels);
                        free(pixels);
                    }
                } else {
                    cwv_gl_tex_upload(bound, duk_to_int(ctx, 3),
                                      duk_to_int(ctx, 4), NULL);
                }
            } else if (nargs >= 6) {
                int w = 0, h = 0;
                unsigned char *pixels = NULL;
                if (gl_source_rgba(ctx, 5, &w, &h, &pixels)) {
                    cwv_gl_tex_upload(bound, w, h, pixels);
                    free(pixels);
                } else if (r && r->js) {
                    char note[VW_CONSOLE_LINE];
                    snprintf(note, sizeof(note),
                             "texImage2D: DOM source has no bitmap (argc=%d)",
                             nargs);
                    js_console_add(r->js, "hint", note);
                }
            }
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "texSubImage2D") == 0) {
            if (nargs >= 9) {
                const unsigned char *pix = NULL;
                duk_size_t len = 0;
                if (duk_is_buffer_data(ctx, 8))
                    pix = (const unsigned char *)duk_get_buffer_data(ctx, 8, &len);
                cwv_gl_tex_upload_sub(cwv_gl_bound_texture(0), duk_to_int(ctx, 2),
                                      duk_to_int(ctx, 3), duk_to_int(ctx, 4),
                                      duk_to_int(ctx, 5), pix);
            }
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "texParameteri") == 0 || strcmp(name, "texParameterf") == 0) {
            cwv_gl_tex_param(cwv_gl_bound_texture(0), duk_to_int(ctx, 1),
                             duk_to_int(ctx, 2));
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "createBuffer") == 0) {
            gl_push_handle(ctx, cwv_gl_buf_create(), "buffer"); return 1; }
        if (strcmp(name, "bindBuffer") == 0) {
            cwv_gl_bind_buffer(duk_to_int(ctx, 0), gl_handle_id(ctx, 1));
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "bufferData") == 0) {
            if (duk_is_buffer_data(ctx, 1)) {
                duk_size_t len = 0;
                const void *data = duk_get_buffer_data(ctx, 1, &len);
                cwv_gl_buf_data(cwv_gl_bound_buffer(), (size_t)len, data);
            } else {
                cwv_gl_buf_data(cwv_gl_bound_buffer(), (size_t)duk_to_int(ctx, 1), NULL);
            }
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "bufferSubData") == 0) {
            if (duk_is_buffer_data(ctx, 2)) {
                duk_size_t len = 0;
                const void *data = duk_get_buffer_data(ctx, 2, &len);
                cwv_gl_buf_sub(cwv_gl_bound_buffer(), (size_t)duk_to_int(ctx, 1),
                               (size_t)len, data);
            }
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "createProgram") == 0) {
            gl_push_handle(ctx, cwv_gl_prog_create(), "program"); return 1; }
        if (strcmp(name, "useProgram") == 0) {
            g_gl_current_program = gl_handle_id(ctx, 0);
            cwv_gl_use_program(g_gl_current_program);
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "bindAttribLocation") == 0) {
            cwv_gl_prog_attrib(gl_handle_id(ctx, 0), duk_to_int(ctx, 1),
                               duk_is_string(ctx, 2) ? duk_get_string(ctx, 2) : "");
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "getAttribLocation") == 0) {
            int at = cwv_gl_prog_attrib_index(gl_handle_id(ctx, 0),
                       duk_is_string(ctx, 1) ? duk_get_string(ctx, 1) : "");
            duk_push_int(ctx, at < 0 ? 0 : at); return 1; }
        if (strcmp(name, "enableVertexAttribArray") == 0) {
            cwv_gl_attrib_enable(duk_to_int(ctx, 0), 1);
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "disableVertexAttribArray") == 0) {
            cwv_gl_attrib_enable(duk_to_int(ctx, 0), 0);
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "vertexAttribPointer") == 0) {
            cwv_gl_attrib_ptr(duk_to_int(ctx, 0), duk_to_int(ctx, 1),
                              (unsigned)duk_to_int(ctx, 2), duk_to_int(ctx, 4),
                              duk_to_int(ctx, 5));
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "uniform1i") == 0 || strcmp(name, "uniform1f") == 0) {
            /* A sampler is the only integer uniform in these shaders. */
            if (duk_is_string(ctx, 0)) {
                cwv_gl_prog_uniform_vec(g_gl_current_program, duk_get_string(ctx, 0),
                                        NULL, 0);
            }
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "uniform4fv") == 0 || strcmp(name, "uniform4f") == 0) {
            float v[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
            if (nargs >= 5) {
                int i;
                for (i = 0; i < 4; i++) v[i] = (float)duk_to_number(ctx, i + 1);
            } else if (duk_is_buffer_data(ctx, 1)) {
                duk_size_t len = 0;
                const float *data = (const float *)duk_get_buffer_data(ctx, 1, &len);
                int i, n = (int)(len / sizeof(float));
                for (i = 0; i < 4 && i < n; i++) v[i] = data[i];
            }
            if (duk_is_string(ctx, 0))
                cwv_gl_prog_uniform_vec(g_gl_current_program, duk_get_string(ctx, 0), v, 4);
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "uniformMatrix4fv") == 0) {
            if (duk_is_buffer_data(ctx, 2)) {
                duk_size_t len = 0;
                const float *m = (const float *)duk_get_buffer_data(ctx, 2, &len);
                int mats = (int)(len / (sizeof(float) * 16u));
                if (duk_is_string(ctx, 0))
                    cwv_gl_prog_uniform_mat4(g_gl_current_program, duk_get_string(ctx, 0),
                                             m, mats > 0 ? mats : 1);
            }
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "viewport") == 0) {
            cwv_gl_viewport(duk_to_int(ctx, 0), duk_to_int(ctx, 1),
                            duk_to_int(ctx, 2), duk_to_int(ctx, 3));
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "scissor") == 0) {
            cwv_gl_scissor(1, duk_to_int(ctx, 0), duk_to_int(ctx, 1),
                           duk_to_int(ctx, 2), duk_to_int(ctx, 3));
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "enable") == 0 || strcmp(name, "disable") == 0) {
            int cap = duk_to_int(ctx, 0);
            int on = (name[0] == 'e');
            if (cap == 0x0C11) cwv_gl_scissor(on, 0, 0, 0, 0);     /* SCISSOR_TEST */
            if (cap == 0x0BE2) cwv_gl_blend(on, 0x0302, 0x0303);   /* BLEND */
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "blendFuncSeparate") == 0 || strcmp(name, "blendFunc") == 0) {
            cwv_gl_blend(1, duk_to_int(ctx, 0), duk_to_int(ctx, 1));
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "clearColor") == 0) {
            cwv_gl_clear_color((float)duk_to_number(ctx, 0), (float)duk_to_number(ctx, 1),
                               (float)duk_to_number(ctx, 2), (float)duk_to_number(ctx, 3));
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "clear") == 0) {
            cwv_gl_clear(duk_to_int(ctx, 0));
            gl_mark_canvas_dirty(r);
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "createFramebuffer") == 0) {
            gl_push_handle(ctx, cwv_gl_fbo_create(), "framebuffer"); return 1; }
        if (strcmp(name, "framebufferTexture2D") == 0) {
            cwv_gl_fbo_attach(gl_handle_id(ctx, 1), gl_handle_id(ctx, 3));
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "bindFramebuffer") == 0) {
            cwv_gl_bind_fbo(gl_handle_id(ctx, 1));
            duk_push_undefined(ctx); return 1; }
        if (strcmp(name, "drawArrays") == 0) {
            cwv_gl_draw_arrays(duk_to_int(ctx, 0), duk_to_int(ctx, 1), duk_to_int(ctx, 2));
            gl_mark_canvas_dirty(r);
            duk_push_undefined(ctx); return 1; }
    }

    /* Return values: enough for the runner to keep going, nothing more. */
    if (strcmp(name, "getShaderParameter") == 0 ||
        strcmp(name, "getProgramParameter") == 0) { duk_push_true(ctx); return 1; }
    if (strcmp(name, "getShaderInfoLog") == 0 ||
        strcmp(name, "getProgramInfoLog") == 0) { duk_push_string(ctx, ""); return 1; }
    if (strcmp(name, "checkFramebufferStatus") == 0) {
        duk_push_int(ctx, 0x8CD5);          /* FRAMEBUFFER_COMPLETE */
        return 1;
    }
    if (strcmp(name, "getAttribLocation") == 0) { duk_push_int(ctx, 0); return 1; }
    if (strcmp(name, "getExtension") == 0) {
        /* Honest "no": a truthy stub would have the runner call methods this
         * context does not implement, which fails as a TypeError inside the
         * game rather than as a clean fallback. */
        duk_push_null(ctx); return 1;
    }
    if (strcmp(name, "getUniformLocation") == 0) {
        /* The location object is the uniform's name: the fixed-function
         * pipeline looks uniforms up by name when they are set. */
        duk_dup(ctx, 1);
        return 1;
    }
    if (strcmp(name, "getActiveUniform") == 0 ||
        strcmp(name, "getActiveAttrib") == 0 ||
        strcmp(name, "getSupportedExtensions") == 0) {
        duk_push_object(ctx); return 1;
    }
    if (strcmp(name, "createShader") == 0 || strcmp(name, "createProgram") == 0 ||
        strcmp(name, "createBuffer") == 0 || strcmp(name, "createTexture") == 0 ||
        strcmp(name, "createFramebuffer") == 0 ||
        strcmp(name, "createRenderbuffer") == 0 ||
        strcmp(name, "createVertexArray") == 0) {
        duk_push_object(ctx); return 1;
    }
    if (strcmp(name, "getParameter") == 0) { duk_push_int(ctx, 4096); return 1; }
    if (strcmp(name, "isContextLost") == 0) { duk_push_false(ctx); return 1; }

    /* Everything else (bindBuffer, texImage2D, clear, drawElements, ...) is a
     * recorded no-op.  A page that checks a return value gets undefined, which
     * is what a real context returns for the void methods. */
    (void)r;
    duk_push_undefined(ctx);
    return 1;
}


static void gl_add_method(duk_context *ctx, int obj_idx, const char *name) {
    duk_push_string(ctx, name);
    duk_push_c_function(ctx, js_gl_method, DUK_VARARGS);
    duk_push_string(ctx, name);
    duk_put_prop_string(ctx, -2, "\xff""cwvName");
    duk_def_prop(ctx, obj_idx, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_SET_ENUMERABLE |
                               DUK_DEFPROP_SET_WRITABLE | DUK_DEFPROP_SET_CONFIGURABLE);
}

/* The method list: the WebGL 1.0 surface plus the few WebGL2 names a runner
 * may probe for.  Anything missing here would throw "not a function", which is
 * exactly what this recorder exists to avoid. */
static const char *const g_gl_method_names[] = {
    "activeTexture", "attachShader", "bindAttribLocation", "bindBuffer",
    "bindFramebuffer", "bindRenderbuffer", "bindTexture", "blendColor",
    "blendEquation", "blendEquationSeparate", "blendFunc", "blendFuncSeparate",
    "bufferData", "bufferSubData", "checkFramebufferStatus", "clear",
    "clearColor", "clearDepth", "clearStencil", "colorMask", "compileShader",
    "compressedTexImage2D", "copyTexImage2D", "copyTexSubImage2D",
    "createBuffer", "createFramebuffer", "createProgram", "createRenderbuffer",
    "createShader", "createTexture", "cullFace", "deleteBuffer",
    "deleteFramebuffer", "deleteProgram", "deleteRenderbuffer", "deleteShader",
    "deleteTexture", "depthFunc", "depthMask", "depthRange", "detachShader",
    "disable", "disableVertexAttribArray", "drawArrays", "drawElements",
    "enable", "enableVertexAttribArray", "finish", "flush",
    "framebufferRenderbuffer", "framebufferTexture2D", "frontFace",
    "generateMipmap", "getActiveAttrib", "getActiveUniform", "getAttribLocation",
    "getContextAttributes", "getError", "getExtension", "getParameter",
    "getProgramInfoLog", "getProgramParameter", "getShaderInfoLog",
    "getShaderParameter", "getShaderPrecisionFormat", "getShaderSource",
    "getSupportedExtensions", "getUniformLocation", "hint", "isBuffer",
    "isContextLost", "isEnabled", "isFramebuffer", "isProgram", "isShader",
    "isTexture", "lineWidth", "linkProgram", "pixelStorei", "polygonOffset",
    "readPixels", "renderbufferStorage", "sampleCoverage", "scissor",
    "shaderSource", "stencilFunc", "stencilMask", "stencilOp", "texImage2D",
    "texParameterf", "texParameteri", "texSubImage2D", "uniform1f", "uniform1fv",
    "uniform1i", "uniform1iv", "uniform2f", "uniform2fv", "uniform2i",
    "uniform2iv", "uniform3f", "uniform3fv", "uniform3i", "uniform3iv",
    "uniform4f", "uniform4fv", "uniform4i", "uniform4iv", "uniformMatrix2fv",
    "uniformMatrix3fv", "uniformMatrix4fv", "useProgram", "validateProgram",
    "vertexAttrib1f", "vertexAttrib1fv", "vertexAttrib2f", "vertexAttrib2fv",
    "vertexAttrib3f", "vertexAttrib3fv", "vertexAttrib4f", "vertexAttrib4fv",
    "vertexAttribPointer", "viewport", "createVertexArray",
    "bindVertexArray", "deleteVertexArray",
    NULL
};

/* Build the context object for one canvas node. */
static void js_gl_push_context(duk_context *ctx, int node_index, int width,
                               int height) {
    int obj_idx, i;
    duk_push_object(ctx);
    obj_idx = duk_get_top_index(ctx);
    for (i = 0; g_gl_method_names[i]; i++) gl_add_method(ctx, obj_idx, g_gl_method_names[i]);

    duk_push_object(ctx); duk_put_prop_string(ctx, obj_idx, "canvas");
    duk_push_int(ctx, width);  duk_put_prop_string(ctx, obj_idx, "drawingBufferWidth");
    duk_push_int(ctx, height); duk_put_prop_string(ctx, obj_idx, "drawingBufferHeight");
    duk_push_boolean(ctx, 0);  duk_put_prop_string(ctx, obj_idx, "isContextLost_probe");

    /* The GL constants the runner compares against.  Only the ones a runner
     * actually reads are needed, but a complete set costs nothing and stops a
     * page from computing with undefined. */
    {
        static const struct { const char *name; int value; } consts[] = {
            {"DEPTH_TEST", 0x0B71}, {"BLEND", 0x0BE2}, {"CULL_FACE", 0x0B44},
            {"SCISSOR_TEST", 0x0C11}, {"TEXTURE_2D", 0x0DE1},
            {"TEXTURE0", 0x84C0}, {"RGBA", 0x1908}, {"UNSIGNED_BYTE", 0x1401},
            {"UNSIGNED_SHORT", 0x1403}, {"FLOAT", 0x1406},
            {"ARRAY_BUFFER", 0x8892}, {"ELEMENT_ARRAY_BUFFER", 0x8893},
            {"STATIC_DRAW", 0x88E4}, {"DYNAMIC_DRAW", 0x88E8},
            {"FRAMEBUFFER", 0x8D40}, {"RENDERBUFFER", 0x8D41},
            {"COLOR_ATTACHMENT0", 0x8CE0}, {"DEPTH_ATTACHMENT", 0x8D00},
            {"FRAMEBUFFER_COMPLETE", 0x8CD5}, {"TRIANGLES", 0x0004},
            {"TRIANGLE_STRIP", 0x0005}, {"LINES", 0x0001},
            {"VERTEX_SHADER", 0x8B31}, {"FRAGMENT_SHADER", 0x8B30},
            {"COMPILE_STATUS", 0x8B81}, {"LINK_STATUS", 0x8B82},
            {"ACTIVE_UNIFORMS", 0x8B86}, {"ACTIVE_ATTRIBUTES", 0x8B89},
            {"MAX_TEXTURE_SIZE", 0x0D33}, {"TEXTURE_MIN_FILTER", 0x2801},
            {"TEXTURE_MAG_FILTER", 0x2800}, {"TEXTURE_WRAP_S", 0x2802},
            {"TEXTURE_WRAP_T", 0x2803}, {"NEAREST", 0x2600}, {"LINEAR", 0x2601},
            {"CLAMP_TO_EDGE", 0x812F}, {"REPEAT", 0x2901},
            {"SRC_ALPHA", 0x0302}, {"ONE_MINUS_SRC_ALPHA", 0x0303},
            {"ONE", 1}, {"ZERO", 0}, {"VIEWPORT", 0x0BA2},
            {"SCISSOR_BOX", 0x0C10}, {"COLOR_CLEAR_VALUE", 0x0C22},
            {"TEXTURE_BINDING_2D", 0x8069}, {"MAX_TEXTURE_IMAGE_UNITS", 0x8872},
            {NULL, 0}
        };
        for (i = 0; consts[i].name; i++) {
            duk_push_int(ctx, consts[i].value);
            duk_put_prop_string(ctx, obj_idx, consts[i].name);
        }
    }
    (void)node_index;
}

static duk_ret_t js_el_get_context(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    char stash_key[40];
    const char *kind = duk_safe_to_string(ctx, 0);

    /* (123) beta-enable-webgl: same object per canvas, like a real context. */
    if (r && kind && idx >= 0 && idx < r->node_count && r->nodes[idx].is_canvas &&
        (strcmp(kind, "webgl") == 0 || strcmp(kind, "experimental-webgl") == 0) &&
        cwv_webgl_enabled()) {
        snprintf(stash_key, sizeof(stash_key), "cwv.webgl.context.%d", idx);
        duk_push_global_stash(ctx);
        duk_get_prop_string(ctx, -1, stash_key);
        if (duk_is_object(ctx, -1)) { duk_remove(ctx, -2); return 1; }
        duk_pop(ctx);                       /* stash */
        /* (124) With a real pipeline behind it, point drawing at this canvas's
         * backing store and remember which node to mark dirty. */
        if (cwv_gl_quality() > 0 && js_canvas_ensure(&r->nodes[idx])) {
            g_gl_canvas_node = idx;
            cwv_gl_target_canvas(r->nodes[idx].canvas_pixels,
                                 r->nodes[idx].canvas_width,
                                 r->nodes[idx].canvas_height);
        }
        js_gl_push_context(ctx, idx, r->nodes[idx].canvas_width,
                           r->nodes[idx].canvas_height);
        /* Which canvas this context belongs to.  A page can hold several
         * contexts (GameMaker keeps an offscreen one), so every call has to
         * route its drawing to the canvas it was made on, not to whichever
         * context was created last. */
        duk_push_int(ctx, idx);
        duk_put_prop_string(ctx, -2, "\xff""node");
        duk_push_global_stash(ctx);
        duk_dup(ctx, -2);
        duk_put_prop_string(ctx, -2, stash_key);
        duk_pop(ctx);
        return 1;
    }
    if (!r || idx < 0 || idx >= r->node_count || !r->nodes[idx].is_canvas ||
        !cwv_canvas_enabled() || !kind || strcmp(kind, "2d") != 0 ||
        !js_canvas_ensure(&r->nodes[idx])) {
        /* (108) Say WHY a context was refused.  A page that asks for webgl
         * and silently gets null is otherwise indistinguishable from a page
         * that draws nothing, which is exactly the confusion this caused. */
        if (r && r->js && kind) {
            char line[VW_CONSOLE_LINE];
            const char *why = "unknown";
            if (!r || idx < 0 || idx >= r->node_count) why = "not a node";
            else if (!r->nodes[idx].is_canvas) why = "element is not a canvas";
            else if (!cwv_canvas_enabled()) why = "canvas disabled (beta-enable-canvas off)";
            else if (strcmp(kind, "2d") != 0) why = "only the 2d context is implemented";
            else why = "backing store allocation failed";
            snprintf(line, sizeof(line), "getContext(\"%s\") returned null: %s", kind, why);
            js_console_add(r->js, "hint", line);
        }
        duk_push_null(ctx); return 1;
    }

    /* HTMLCanvasElement.getContext("2d") returns the same context object for
     * the lifetime of a canvas. Keep it rooted in the global stash so repeated
     * getContext calls preserve fillStyle/globalAlpha and object identity. */
    snprintf(stash_key, sizeof(stash_key), "cwv.canvas.context.%d", idx);
    duk_push_global_stash(ctx);
    duk_get_prop_string(ctx, -1, stash_key);
    if (duk_is_object(ctx, -1)) {
        duk_remove(ctx, -2); /* discard stash, return cached context */
        return 1;
    }
    duk_pop_2(ctx); /* no cached context */

    duk_push_object(ctx);
    duk_push_int(ctx, idx);
    duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("canvas_idx"));
    duk_push_string(ctx, "#000000"); duk_put_prop_string(ctx, -2, "fillStyle");
    duk_push_string(ctx, "10px sans-serif"); duk_put_prop_string(ctx, -2, "font");
    duk_push_string(ctx, "start"); duk_put_prop_string(ctx, -2, "textAlign");
    duk_push_string(ctx, "alphabetic"); duk_put_prop_string(ctx, -2, "textBaseline");
    duk_push_number(ctx, 1.0); duk_put_prop_string(ctx, -2, "globalAlpha");
    duk_push_string(ctx, "#000000"); duk_put_prop_string(ctx, -2, "strokeStyle");
    duk_push_number(ctx, 1.0); duk_put_prop_string(ctx, -2, "lineWidth");
    duk_push_string(ctx, "butt"); duk_put_prop_string(ctx, -2, "lineCap");
    duk_push_string(ctx, "miter"); duk_put_prop_string(ctx, -2, "lineJoin");
    duk_push_number(ctx, 10.0); duk_put_prop_string(ctx, -2, "miterLimit");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "lineDashOffset");
    /* (86) the full Chrome state surface, present from the first getContext */
    duk_push_string(ctx, "ltr"); duk_put_prop_string(ctx, -2, "direction");
    duk_push_string(ctx, "source-over"); duk_put_prop_string(ctx, -2, "globalCompositeOperation");
    duk_push_boolean(ctx, 1); duk_put_prop_string(ctx, -2, "imageSmoothingEnabled");
    duk_push_string(ctx, "low"); duk_put_prop_string(ctx, -2, "imageSmoothingQuality");
    duk_push_string(ctx, "rgba(0,0,0,0)"); duk_put_prop_string(ctx, -2, "shadowColor");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "shadowBlur");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "shadowOffsetX");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "shadowOffsetY");
    duk_push_string(ctx, "none"); duk_put_prop_string(ctx, -2, "filter");
    duk_push_string(ctx, "0px"); duk_put_prop_string(ctx, -2, "letterSpacing");
    duk_push_string(ctx, "0px"); duk_put_prop_string(ctx, -2, "wordSpacing");
    duk_push_string(ctx, "auto"); duk_put_prop_string(ctx, -2, "fontKerning");
    duk_push_string(ctx, "normal"); duk_put_prop_string(ctx, -2, "fontStretch");
    duk_push_string(ctx, "normal"); duk_put_prop_string(ctx, -2, "fontVariantCaps");
    duk_push_string(ctx, "auto"); duk_put_prop_string(ctx, -2, "textRendering");
    duk_push_array(ctx); duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("canvas_line_dash"));
    { const double identity[6] = {1.0,0.0,0.0,1.0,0.0,0.0};
      duk_push_array(ctx);
      for (int ti=0; ti<6; ti++) { duk_push_number(ctx, identity[ti]); duk_put_prop_index(ctx, -2, (duk_uarridx_t)ti); }
      duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("canvas_transform")); }
    /* ctx.canvas (Chrome/Firefox) points back at the owning element. */
    duk_push_this(ctx);
    duk_put_prop_string(ctx, -2, "canvas");
    js_register(ctx, JS_CANVAS_METHODS,
                sizeof(JS_CANVAS_METHODS) / sizeof(JS_CANVAS_METHODS[0]));
    duk_push_global_stash(ctx);
    duk_dup(ctx, -2);
    duk_put_prop_string(ctx, -2, stash_key);
    duk_pop(ctx); /* leave context object as the return value */
    return 1;
}

/* (99) defined further down, with the click path */
static duk_ret_t vw_event_prevent_default(duk_context *ctx);
static duk_ret_t vw_event_stop_propagation(duk_context *ctx);
static int js_dispatch(CwvRenderer *r, int node_index, const char *type,
                       const char *key, const char *code, int key_code,
                       double cx, double cy, int repeat);

/* ---- (99) localStorage ---------------------------------------------------
 * A persistent key/value store in the app folder (cwv_platform_path_root()):
 * "key=value" lines, percent-escaped so values may hold any character.  On a
 * read-only root (Vita app0:) writes fail silently and the values still live
 * for the session, which is what a browser does in private mode. */
#define CWV_LS_MAX      48
#define CWV_LS_KEY      64
#define CWV_LS_VALUE    512
struct CwvLocalStorage {
    int loaded;
    int count;
    struct { char key[CWV_LS_KEY]; char value[CWV_LS_VALUE]; } items[CWV_LS_MAX];
};
static struct CwvLocalStorage g_ls;

static void ls_path(char *out, size_t cap) {
    /* (100) the writable data folder, which is the app folder everywhere
     * except Vita (ux0:data/<TITLEID>, beside settings.cfg) */
    const char *root = cwv_platform_storage_dir();
    if (!root || !*root) root = cwv_platform_path_root();
    snprintf(out, cap, "%s/cwv_storage.txt", root ? root : ".");
}

static void ls_unescape(char *s) {
    char *w = s;
    const char *r = s;
    while (*r) {
        if (r[0] == '%' && r[1] && r[2]) {
            int hi = r[1] <= '9' ? r[1] - '0' : (r[1] | 32) - 'a' + 10;
            int lo = r[2] <= '9' ? r[2] - '0' : (r[2] | 32) - 'a' + 10;
            *w++ = (char)((hi << 4) | lo);
            r += 3;
        } else {
            *w++ = *r++;
        }
    }
    *w = 0;
}

static void ls_load(void) {
    FILE *f;
    char path[320], line[CWV_LS_KEY + CWV_LS_VALUE + 8];
    if (g_ls.loaded) return;
    g_ls.loaded = 1;
    g_ls.count = 0;
    ls_path(path, sizeof(path));
    f = fopen(path, "rb");
    if (!f) return;
    while (fgets(line, sizeof(line), f) && g_ls.count < CWV_LS_MAX) {
        char *eq = strchr(line, '=');
        size_t n;
        if (!eq) continue;
        *eq = 0;
        n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        n = strlen(eq + 1);
        while (n && (eq[1 + n - 1] == '\n' || eq[1 + n - 1] == '\r')) eq[1 + --n] = 0;
        snprintf(g_ls.items[g_ls.count].key, CWV_LS_KEY, "%s", line);
        ls_unescape(eq + 1);
        snprintf(g_ls.items[g_ls.count].value, CWV_LS_VALUE, "%s", eq + 1);
        g_ls.count++;
    }
    fclose(f);
}

static void ls_save(void) {
    FILE *f;
    char path[320];
    int i;
    ls_path(path, sizeof(path));
    f = fopen(path, "wb");
    if (!f) return;                       /* read-only root: session only */
    for (i = 0; i < g_ls.count; i++) {
        const unsigned char *v = (const unsigned char *)g_ls.items[i].value;
        fprintf(f, "%s=", g_ls.items[i].key);
        while (*v) {
            if (*v < 0x20 || *v == '%' || *v == 0x7f) fprintf(f, "%%%02X", *v);
            else fputc(*v, f);
            v++;
        }
        fputc('\n', f);
    }
    fclose(f);
}

static int ls_index(const char *key) {
    int i;
    ls_load();
    for (i = 0; i < g_ls.count; i++)
        if (!strcmp(g_ls.items[i].key, key)) return i;
    return -1;
}

static duk_ret_t js_ls_get_item(duk_context *ctx) {
    const char *key = duk_to_string(ctx, 0);
    int i = key ? ls_index(key) : -1;
    if (i < 0) { duk_push_null(ctx); return 1; }
    duk_push_string(ctx, g_ls.items[i].value);
    return 1;
}

static duk_ret_t js_ls_set_item(duk_context *ctx) {
    const char *key = duk_to_string(ctx, 0);
    const char *value = duk_to_string(ctx, 1);
    int i;
    if (!key || !*key) return 0;
    i = ls_index(key);
    if (i < 0) {
        if (g_ls.count >= CWV_LS_MAX) return 0;
        i = g_ls.count++;
        snprintf(g_ls.items[i].key, CWV_LS_KEY, "%s", key);
    }
    snprintf(g_ls.items[i].value, CWV_LS_VALUE, "%s", value ? value : "");
    ls_save();
    return 0;
}

static duk_ret_t js_ls_remove_item(duk_context *ctx) {
    const char *key = duk_to_string(ctx, 0);
    int i = key ? ls_index(key) : -1;
    if (i >= 0) {
        int j;
        for (j = i; j + 1 < g_ls.count; j++) g_ls.items[j] = g_ls.items[j + 1];
        g_ls.count--;
        ls_save();
    }
    return 0;
}

static duk_ret_t js_ls_clear(duk_context *ctx) {
    (void)ctx;
    ls_load();
    g_ls.count = 0;
    ls_save();
    return 0;
}

static duk_ret_t js_ls_key(duk_context *ctx) {
    int i = duk_get_int_default(ctx, 0, -1);
    ls_load();
    if (i < 0 || i >= g_ls.count) { duk_push_null(ctx); return 1; }
    duk_push_string(ctx, g_ls.items[i].key);
    return 1;
}

static duk_ret_t js_ls_length(duk_context *ctx) {
    ls_load();
    duk_push_int(ctx, g_ls.count);
    return 1;
}

/* (99) window/document-level listeners: node_index -1 is the "global" scope.
 * This is the hook a ModKit shim uses to inject console keys into a page. */
static duk_ret_t js_global_add_event_listener(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    const char *event = duk_to_string(ctx, 0);
    char key[16];
    if (!r || !r->js || !event || !*event) { duk_push_false(ctx); return 1; }
    if (!duk_is_function(ctx, 1) || r->js->listener_count >= VW_MAX_LISTENERS) {
        duk_push_false(ctx);
        return 1;
    }
    snprintf(key, sizeof(key), "e%d", r->js->listener_count);
    duk_push_global_object(ctx);
    duk_get_prop_string(ctx, -1, "__vw_events");
    duk_dup(ctx, 1);
    duk_put_prop_string(ctx, -2, key);
    duk_pop_2(ctx);
    r->js->listeners[r->js->listener_count].node_index = -1;
    snprintf(r->js->listeners[r->js->listener_count].type,
             sizeof(r->js->listeners[0].type), "%s", event);
    snprintf(r->js->listeners[r->js->listener_count].fn_key,
             sizeof(r->js->listeners[0].fn_key), "%s", key);
    r->js->listener_count++;
    duk_push_true(ctx);
    return 1;
}

static duk_ret_t js_global_remove_event_listener(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    const char *event = duk_to_string(ctx, 0);
    int i;
    if (!r || !r->js || !event) return 0;
    for (i = 0; i < r->js->listener_count; i++) {
        if (r->js->listeners[i].node_index != -1) continue;
        if (strcmp(r->js->listeners[i].type, event)) continue;
        r->js->listeners[i].node_index = -2;   /* removed */
    }
    return 0;
}

/* dispatchEvent(ev): reads type/key/code/keyCode/clientX/clientY off any
 * object, so both `new KeyboardEvent(...)` and a plain object literal work. */
static duk_ret_t js_global_dispatch_event(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    const char *type, *key = NULL, *code = NULL;
    int key_code = 0;
    double cx = 0.0, cy = 0.0;
    if (!r || !r->js || !duk_is_object(ctx, 0)) { duk_push_false(ctx); return 1; }
    duk_get_prop_string(ctx, 0, "type");
    type = duk_is_string(ctx, -1) ? duk_get_string(ctx, -1) : NULL;
    duk_pop(ctx);
    if (!type || !*type) { duk_push_false(ctx); return 1; }
    duk_get_prop_string(ctx, 0, "key");
    if (duk_is_string(ctx, -1)) key = duk_get_string(ctx, -1);
    duk_pop(ctx);
    duk_get_prop_string(ctx, 0, "code");
    if (duk_is_string(ctx, -1)) code = duk_get_string(ctx, -1);
    duk_pop(ctx);
    duk_get_prop_string(ctx, 0, "keyCode");
    key_code = duk_get_int_default(ctx, -1, 0);
    duk_pop(ctx);
    duk_get_prop_string(ctx, 0, "clientX");
    cx = duk_get_number_default(ctx, -1, 0.0);
    duk_pop(ctx);
    duk_get_prop_string(ctx, 0, "clientY");
    cy = duk_get_number_default(ctx, -1, 0.0);
    duk_pop(ctx);
    duk_push_boolean(ctx, js_dispatch(r, -1, type, key, code, key_code,
                                      cx, cy, 0) ? 0 : 1);
    return 1;
}

/* new KeyboardEvent(type, {key, code, keyCode}) / new Event(type) /
 * new CustomEvent(type, {detail}) - enough shape for shims and tests. */
static duk_ret_t js_event_ctor(duk_context *ctx) {
    const char *type = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "";
    duk_push_object(ctx);
    duk_push_string(ctx, type);
    duk_put_prop_string(ctx, -2, "type");
    if (duk_is_object(ctx, 1)) {
        static const char *copied[] = {"key", "code", "keyCode", "which",
                                       "clientX", "clientY", "detail", "bubbles",
                                       "cancelable"};
        size_t i;
        for (i = 0; i < sizeof(copied) / sizeof(copied[0]); i++) {
            duk_get_prop_string(ctx, 1, copied[i]);
            if (!duk_is_undefined(ctx, -1))
                duk_put_prop_string(ctx, -2, copied[i]);
            else
                duk_pop(ctx);
        }
    }
    duk_push_boolean(ctx, 0);
    duk_put_prop_string(ctx, -2, "defaultPrevented");
    duk_push_c_function(ctx, vw_event_prevent_default, 0);
    duk_put_prop_string(ctx, -2, "preventDefault");
    duk_push_c_function(ctx, vw_event_stop_propagation, 0);
    duk_put_prop_string(ctx, -2, "stopPropagation");
    return 1;
}

static duk_ret_t js_el_add_event_listener(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    const char *event = duk_to_string(ctx, 0);
    if (!r || !r->js || idx < 0 || idx >= r->node_count) { duk_push_false(ctx); return 1; }
    /* (99) Any event type is accepted.  The engine raises click, keydown,
     * keyup, keypress, pointer/mouse/touch events and whatever a mod dispatches
     * itself through dispatchEvent(); an unknown type is simply never fired,
     * which is what a browser does too. */
    if (!event || !*event) {
        duk_push_false(ctx);
        return 1;
    }
    if (!duk_is_function(ctx, 1) || r->js->listener_count >= VW_MAX_LISTENERS) {
        duk_push_false(ctx);
        return 1;
    }
    /* Store the function under a unique key in the JS "__vw_events" object,
       then remember (node index, key) here. */
    char key[16];
    snprintf(key, sizeof(key), "e%d", r->js->listener_count);
    duk_push_global_object(ctx);
    duk_get_prop_string(ctx, -1, "__vw_events");
    duk_dup(ctx, 1);                                    /* the function */
    duk_put_prop_string(ctx, -2, key);
    duk_pop_2(ctx);
    r->js->listeners[r->js->listener_count].node_index = idx;
    snprintf(r->js->listeners[r->js->listener_count].type,
             sizeof(r->js->listeners[0].type), "%s", event);
    snprintf(r->js->listeners[r->js->listener_count].fn_key,
             sizeof(r->js->listeners[0].fn_key), "%s", key);
    r->js->listener_count++;
    duk_push_true(ctx);
    return 1;
}

/* removeEventListener: best-effort match by function identity.  Removed
 * listeners are marked with node_index = -2 (never a real node). */
static duk_ret_t js_el_remove_event_listener(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    int i;
    if (!r || !r->js || idx < 0) return 0;
    for (i = 0; i < r->js->listener_count; i++) {
        if (r->js->listeners[i].node_index != idx) continue;
        duk_push_global_object(ctx);
        duk_get_prop_string(ctx, -1, "__vw_events");
        duk_get_prop_string(ctx, -1, r->js->listeners[i].fn_key);
        if (duk_is_function(ctx, -1) && duk_strict_equals(ctx, 0, -1))
            r->js->listeners[i].node_index = -2;         /* removed */
        duk_pop_3(ctx);
    }
    return 0;   /* Chrome: undefined */
}

/* el.hidden (standard DOM): display:none on the element and its direct
 * text content, like the old hide()/show() methods did. */
static duk_ret_t js_prop_hidden_get(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    if (!r || idx < 0 || idx >= r->node_count) { duk_push_false(ctx); return 1; }
    duk_push_boolean(ctx, r->nodes[idx].display_none ? 1 : 0);
    return 1;
}

static duk_ret_t js_prop_hidden_set(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx), owner, hide;
    if (!r || idx < 0 || idx >= r->node_count) return 0;
    hide = duk_to_boolean(ctx, 0) ? 1 : 0;
    r->nodes[idx].display_none = hide;
    owner = js_text_owner(r, idx);
    if (owner != idx) r->nodes[owner].display_none = hide;
    /* Chrome hides the whole subtree, not just the element and its text
       child.  Nodes are in document order, so every node deeper than idx
       until depth drops back to idx's level is a descendant. */
    { int i;
      for (i = idx + 1; i < r->node_count; i++) {
          if (r->nodes[i].depth <= r->nodes[idx].depth) break;
          r->nodes[i].display_none = hide;
      }
    }
    return 0;
}

/* ---- standard-DOM accessor properties --------------------------------------
 * Pages written for Chrome assign `el.textContent = "..."`, read/write
 * `el.value` on form controls, and set `el.style.cssText = "..."`.  These
 * accessors live on the element prototype and map onto the same
 * setText/getValue/setStyle code as the named methods.  (style.cssText is
 * write-oriented: reading it back gives "".) */

static duk_ret_t js_prop_text_get(duk_context *ctx)  { return js_el_get_text(ctx); }
static duk_ret_t js_prop_text_set(duk_context *ctx)  { return js_el_set_text(ctx); }
static duk_ret_t js_prop_value_get(duk_context *ctx) { return js_el_get_value(ctx); }
static duk_ret_t js_prop_value_set(duk_context *ctx) { return js_el_set_value(ctx); }

/* The `this` of the cssText pair is the little style object; it carries
 * the element's node index in its own hidden "idx". */
static int js_style_this_idx(duk_context *ctx) {
    int idx;
    duk_push_this(ctx);
    duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("idx"));
    idx = duk_get_int_default(ctx, -1, -1);
    duk_pop_2(ctx);
    return idx;
}

static duk_ret_t js_style_csstext_get(duk_context *ctx) {
    (void)js_style_this_idx(ctx);
    duk_push_string(ctx, "");       /* write-oriented; reads give "" */
    return 1;
}

static duk_ret_t js_style_csstext_set(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_style_this_idx(ctx);
    const char *css = duk_to_string(ctx, 0);
    if (!r || idx < 0 || idx >= r->node_count) return 0;
    style_apply_inline(r, &r->nodes[idx], css);
    return 0;
}

/* el.style -> a per-lookup style object with a cssText accessor. */
static duk_ret_t js_prop_style_get(duk_context *ctx) {
    int idx = js_this_element(ctx);
    if (idx < 0) { duk_push_undefined(ctx); return 1; }
    duk_push_object(ctx);                       /* the style object */
    duk_push_int(ctx, idx);
    duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("idx"));
    duk_push_string(ctx, "cssText");
    duk_push_c_function(ctx, js_style_csstext_get, 0);
    duk_push_c_function(ctx, js_style_csstext_set, 1);
    duk_def_prop(ctx, -4, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_HAVE_SETTER
                          | DUK_DEFPROP_SET_CONFIGURABLE);
    return 1;
}

/* The custom element API (setText/setStyle/on("activate")/setActive/...)
 * was REMOVED: pages must use standard DOM only (textContent, style.cssText,
 * className, hidden, addEventListener) until the engine reaches ES10-level
 * support.  The standard accessors below map onto the same node fields the
 * old methods used. */

/* --------------------------------------------------------------------------
 * document + query engine
 * ------------------------------------------------------------------------ */

/* querySelector/querySelectorAll use the shared tree-aware CSS selector
 * matcher: compound selectors, descendant/child/adjacent/general sibling
 * combinators, structural nth-child families, and comma-separated lists. */

static duk_ret_t js_doc_get_element_by_id(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    const char *id = duk_to_string(ctx, 0);
    int i, found = -1;
    if (!r) { duk_push_null(ctx); return 1; }
    for (i = 0; i < r->node_count; i++) {
        if (r->nodes[i].id[0] && !strcmp(r->nodes[i].id, id)) { found = i; break; }
    }
    /* Not a box element?  Try inline elements (kept in the id map). */
    if (found < 0) {
        for (i = 0; i < r->id_map_count; i++)
            if (!strcmp(r->id_map[i].id, id)) { found = r->id_map[i].node_index; break; }
    }
    js_push_element(ctx, found);
    return 1;
}

static duk_ret_t js_doc_query_selector(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    const char *sel = duk_to_string(ctx, 0);
    int i, found = -1;
    if (!r) { duk_push_null(ctx); return 1; }
    for (i = 0; i < r->node_count; i++) {
        if (selector_matches_node(sel, r, i, 0)) { found = i; break; }
    }
    js_push_element(ctx, found);
    return 1;
}

static duk_ret_t js_doc_query_selector_all(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    const char *sel = duk_to_string(ctx, 0);
    int i;
    duk_push_array(ctx);
    if (!r) return 1;
    int count = 0;
    for (i = 0; i < r->node_count; i++) {
        if (!selector_matches_node(sel, r, i, 0)) continue;
        js_push_element(ctx, i);
        duk_put_prop_index(ctx, -2, count++);
    }
    return 1;
}

/* location.href getter/setter: the most common Chrome navigation form. */
/* (105) location.<part>.
 *
 * location only had assign() and href, so `location.search` was undefined and
 * GameMaker's start-up crashed reading `location.search[0]` to parse its query
 * string.  One C accessor answers every part from the current page URL, and
 * the JS shim below turns it into the getters a browser exposes. */
/* (105) alert / confirm / prompt.
 *
 * There is no modal dialog on a console page, but these are not optional in
 * practice: real builds call alert() in a warning path, and a missing global
 * threw a ReferenceError that aborted the game's start-up.  alert() logs to
 * the page console (which is where a console user would see it anyway),
 * confirm() answers true, prompt() answers null. */
static duk_ret_t js_alert(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    char line[VW_CONSOLE_LINE];
    const char *msg = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0)
                                            : duk_safe_to_string(ctx, 0);
    if (r && r->js) {
        snprintf(line, sizeof(line), "alert: %.200s", msg ? msg : "");
        js_console_add(r->js, "log", line);
    }
    return 0;
}

static duk_ret_t js_confirm(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    char line[VW_CONSOLE_LINE];
    const char *msg = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "";
    if (r && r->js) {
        snprintf(line, sizeof(line), "confirm (answered true): %.180s", msg);
        js_console_add(r->js, "log", line);
    }
    duk_push_true(ctx);
    return 1;
}

static duk_ret_t js_prompt(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    char line[VW_CONSOLE_LINE];
    const char *msg = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "";
    if (r && r->js) {
        snprintf(line, sizeof(line), "prompt (answered null): %.180s", msg);
        js_console_add(r->js, "log", line);
    }
    duk_push_null(ctx);
    return 1;
}

static duk_ret_t js_location_part(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    const char *part = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "";
    const char *url = (r ? r->base_url : "");
    const char *scheme_end = strstr(url, "://");
    size_t scheme_len = scheme_end ? (size_t)(scheme_end - url) : 0;
    const char *after = scheme_end ? scheme_end + 3 : url;
    const char *path = strchr(after, '/');
    size_t host_len = path ? (size_t)(path - after) : strlen(after);

    if (!strcmp(part, "href")) { duk_push_string(ctx, url); return 1; }
    if (!strcmp(part, "protocol")) {
        char proto[16];
        snprintf(proto, sizeof(proto), "%.*s:", (int)scheme_len, url);
        duk_push_string(ctx, scheme_end ? proto : "file:");
        return 1;
    }
    if (!strcmp(part, "host") || !strcmp(part, "hostname")) {
        duk_push_lstring(ctx, after, host_len);
        return 1;
    }
    if (!strcmp(part, "port")) { duk_push_string(ctx, ""); return 1; }
    if (!strcmp(part, "origin")) {
        char origin[512];
        snprintf(origin, sizeof(origin), "%.*s://%.*s", (int)scheme_len, url,
                 (int)host_len, after);
        duk_push_string(ctx, origin);
        return 1;
    }
    if (!strcmp(part, "pathname")) {
        const char *end;
        if (!path) { duk_push_string(ctx, "/"); return 1; }
        end = strpbrk(path, "?#");
        duk_push_lstring(ctx, path, end ? (size_t)(end - path) : strlen(path));
        return 1;
    }
    if (!strcmp(part, "search")) {
        const char *q = strchr(url, '?');
        const char *h = q ? strchr(q, '#') : NULL;
        if (!q) { duk_push_string(ctx, ""); return 1; }
        duk_push_lstring(ctx, q, h ? (size_t)(h - q) : strlen(q));
        return 1;
    }
    if (!strcmp(part, "hash")) {
        const char *h = strchr(url, '#');
        duk_push_string(ctx, h ? h : "");
        return 1;
    }
    duk_push_string(ctx, "");
    return 1;
}

static duk_ret_t js_location_href_get(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    duk_push_string(ctx, (r && r->base_url[0]) ? r->base_url : "");
    return 1;
}

static duk_ret_t js_location_href_set(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    const char *url = duk_to_string(ctx, 0);
    if (!r || !url || !url[0]) return 0;
    snprintf(r->pending_navigation, sizeof(r->pending_navigation), "%s", url);
    return 0;
}

/* document.location.assign(url): navigate after the current frame. */
static duk_ret_t js_doc_location_assign(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    const char *url = duk_to_string(ctx, 0);
    if (!r || !url) return 0;
    snprintf(r->pending_navigation, sizeof(r->pending_navigation), "%s", url);
    snprintf(r->pending_target, sizeof(r->pending_target), "app");
    return 0;
}

/* --------------------------------------------------------------------------
 * timers: setTimeout / setInterval / clearTimeout / clearInterval
 * ------------------------------------------------------------------------ */

/* Register a timer; helper for both setTimeout and setInterval. */
static duk_ret_t js_timer_common(duk_context *ctx, int is_interval) {
    CwvRenderer *r = js_get_renderer(ctx);
    int slot;
    unsigned long long ms;
    if (!r || !r->js) { duk_push_int(ctx, -1); return 1; }
    if (!duk_is_function(ctx, 0)) { duk_push_int(ctx, -1); return 1; }
    for (slot = 0; slot < VW_MAX_TIMERS; slot++)
        if (!r->js->timers[slot].active) break;
    if (slot >= VW_MAX_TIMERS) { duk_push_int(ctx, -1); return 1; }
    ms = (unsigned long long)duk_get_number_default(ctx, 1, 0.0);
    /* Store the callback under a unique key in the JS "__vw_timers" object. */
    char key[16];
    snprintf(key, sizeof(key), "t%d", slot);
    duk_push_global_object(ctx);
    duk_get_prop_string(ctx, -1, "__vw_timers");
    duk_dup(ctx, 0);
    duk_put_prop_string(ctx, -2, key);
    duk_pop_2(ctx);
    r->js->timers[slot].active = 1;
    r->js->timers[slot].is_interval = is_interval;
    r->js->timers[slot].period = is_interval ? ms : 0;
    r->js->timers[slot].next_ms = js_now_ms() + ms;
    snprintf(r->js->timers[slot].fn_key, sizeof(r->js->timers[slot].fn_key), "%s", key);
    duk_push_int(ctx, slot);
    return 1;
}

/* (97) requestAnimationFrame / cancelAnimationFrame.  The host renders once
 * per js_tick(), so a rAF callback is simply "run me next frame" - which is
 * exactly the contract games and canvas demos expect.  The callback gets the
 * frame timestamp in milliseconds, the same clock performance.now() reports. */
static duk_ret_t js_request_animation_frame(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int slot;
    char key[16];
    if (!r || !r->js) { duk_push_int(ctx, -1); return 1; }
    if (!duk_is_function(ctx, 0)) { duk_push_int(ctx, -1); return 1; }
    for (slot = 0; slot < VW_MAX_RAF; slot++)
        if (!r->js->raf[slot].active) break;
    if (slot >= VW_MAX_RAF) { duk_push_int(ctx, -1); return 1; }
    snprintf(key, sizeof(key), "r%d", slot);
    duk_push_global_object(ctx);
    duk_get_prop_string(ctx, -1, "__vw_raf");
    duk_dup(ctx, 0);
    duk_put_prop_string(ctx, -2, key);
    duk_pop_2(ctx);
    r->js->raf[slot].active = 1;
    snprintf(r->js->raf[slot].fn_key, sizeof(r->js->raf[slot].fn_key), "%s", key);
    duk_push_int(ctx, slot + 1);      /* 1-based id, 0 is never valid */
    return 1;
}

static duk_ret_t js_cancel_animation_frame(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int id = duk_get_int_default(ctx, 0, -1) - 1;
    if (r && r->js && id >= 0 && id < VW_MAX_RAF) r->js->raf[id].active = 0;
    return 0;
}

/* performance.now(): monotonic milliseconds from engine start. */
static duk_ret_t js_performance_now(duk_context *ctx) {
    duk_push_number(ctx, (double)js_now_ms());
    return 1;
}

static duk_ret_t js_set_timeout(duk_context *ctx)   { return js_timer_common(ctx, 0); }
static duk_ret_t js_set_interval(duk_context *ctx)  { return js_timer_common(ctx, 1); }

/* clearTimeout and clearInterval are the same function (id = the int the
 * set* call returned). */
static duk_ret_t js_clear_timer(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int id = duk_get_int_default(ctx, 0, -1);
    if (!r || !r->js || id < 0 || id >= VW_MAX_TIMERS) return 0;
    r->js->timers[id].active = 0;
    return 0;
}

/* --------------------------------------------------------------------------
 * THE REGISTRIES: one row per exposed JS function.
 * To add a function: implement it above, then add one row here.  The
 * tables are walked once when the JS context is created.
 * ------------------------------------------------------------------------ */



/* ---- fetch(url, callback) ------------------------------------------------
 * Minimal synchronous network fetch for page scripts (Android-WebView-style
 * capability, not browsing).  `callback(status, text)` always runs:
 *   status >= 0 : HTTP status code, text = response body (NUL-terminated,
 *                 truncated at JS_FETCH_MAX bytes)
 *   status -1   : failure - no network, bad URL, connection error, or no
 *                 fetch hook registered on this host.  text is "".
 * The return value is `true` when the request completed (status >= 0) and
 * `false` on failure, so scripts can branch without a callback.
 * NEVER THROWS: a throwing callback or a missing hook only produces console
 * lines; the render loop keeps running in every case.  v1 is synchronous
 * (it blocks the render thread until the request finishes or fails) and
 * only supports http/https GET. */
#define JS_FETCH_MAX (256 * 1024)


/* Response body for the promise path: Promise.resolve(body) so the common
 * Chrome pattern  fetch(u).then(r => r.text()).then(s => ...) works. */
static duk_ret_t js_response_text(duk_context *ctx) {
    const char *body = duk_get_string(ctx, -1);   /* stashed body prop (self is at 0) */
    duk_get_prop_string(ctx, 0, "__vw_body");
    body = duk_get_string(ctx, -1);
    duk_pop(ctx);
    duk_get_global_string(ctx, "Promise");
    duk_get_prop_string(ctx, -1, "resolve");
    duk_remove(ctx, -2);
    duk_push_string(ctx, body ? body : "");
    if (duk_pcall(ctx, 1) != DUK_EXEC_SUCCESS) { duk_pop(ctx); duk_push_undefined(ctx); }
    return 1;
}

/* fetch(url) without a callback: Chrome semantics - returns a Promise that
 * resolves to a Response-like {ok, status, text()}.  Rejection only
 * happens for a missing network backend... to keep existing pages simple
 * we still RESOLVE (with ok:false, status:-1), matching the old graceful
 * failure the callback path documents. */
static duk_ret_t js_fetch_promise(duk_context *ctx, CwvRenderer *r, CwvJs *js, const char *url) {
    char *body = (char *)malloc(JS_FETCH_MAX);
    int status = -1;
    if (!body) { duk_push_undefined(ctx); return 1; }
    if (r && r->fetch_hook) {
        status = r->fetch_hook(url, body, JS_FETCH_MAX, r->fetch_userdata);
        if (status < 0) body[0] = 0;
    } else if (js) {
        js_console_add(js, "warn",
            "fetch: no network backend registered on this host; "
            "resolving with ok:false");
    }
    /* Build the Response, then Promise.resolve(response). */
    duk_push_object(ctx);                       /* response */
    duk_push_boolean(ctx, status >= 0);
    duk_put_prop_string(ctx, -2, "ok");
    duk_push_int(ctx, (duk_int_t)status);
    duk_put_prop_string(ctx, -2, "status");
    duk_push_string(ctx, (status >= 0) ? body : "");
    duk_put_prop_string(ctx, -2, "__vw_body");
    duk_push_c_function(ctx, js_response_text, 0);
    duk_put_prop_string(ctx, -2, "text");
    duk_get_global_string(ctx, "Promise");
    duk_get_prop_string(ctx, -1, "resolve");
    duk_remove(ctx, -2);                        /* [response, resolve] */
    duk_swap(ctx, -2, -1);                      /* [resolve, response] */
    if (duk_pcall(ctx, 1) != DUK_EXEC_SUCCESS) { duk_pop(ctx); duk_push_undefined(ctx); }
    free(body);
    return 1;
}

/* (103) XMLHttpRequest - the synchronous subset.
 *
 * The engine's own fetch() is synchronous (it blocks until the request
 * finishes or fails), so XHR follows the same model: send() performs the
 * request and fires onload/onerror before returning.  That is enough for
 * asset loaders that only need the body, and it is honest about what it is -
 * it does NOT reorder work the way a browser's async XHR does.
 *
 * Supported: new XMLHttpRequest(), open(method,url[,async]), send([body]),
 * abort(), readyState, status, statusText, responseText, response,
 * responseType ("text" only), onload/onerror/onreadystatechange and
 * addEventListener for "load"/"error". */
#define XHR_MAX  (256 * 1024)

static duk_ret_t xhr_open(duk_context *ctx) {
    duk_push_this(ctx);
    duk_push_string(ctx, duk_safe_to_string(ctx, 1));   /* url */
    duk_put_prop_string(ctx, -2, "_url");
    /* (112) open(method, url, async).  async=false is a synchronous request:
     * send() completes before it returns, which is what a loader reading its
     * own local files needs.  Omitted means async, like a browser. */
    duk_push_boolean(ctx, !(duk_get_top(ctx) > 2 && !duk_to_boolean(ctx, 2)));
    duk_put_prop_string(ctx, -2, "_async");
    duk_push_string(ctx, duk_safe_to_string(ctx, 0));   /* method */
    duk_put_prop_string(ctx, -2, "_method");
    duk_push_int(ctx, 1);                               /* OPENED */
    duk_put_prop_string(ctx, -2, "readyState");
    duk_pop(ctx);
    return 0;
}


/* (112) XHR completion.
 *
 * A browser's send() returns immediately and the response arrives on a later
 * task, so `xhr.send(); xhr.onload = fn;` works.  Firing inside send() broke
 * that ordering: the handler was attached to a request that had already
 * finished, and GameMaker's asset loader never saw a single completion.
 *
 * Local resources are read through the same path <script src> and <img> use,
 * so a file:/// page can fetch its own files; anything else goes to the
 * console network seam. */
static void xhr_complete(CwvRenderer *r, int obj_idx) {
    duk_context *ctx = r->js->ctx;
    char resolved[1200];
    const char *url;
    int status = -1;

    duk_dup(ctx, obj_idx);
    duk_get_prop_string(ctx, -1, "_url");
    url = duk_is_string(ctx, -1) ? duk_get_string(ctx, -1) : "";
    resolve_url(r->base_url, url, resolved, sizeof(resolved));
    duk_pop(ctx);                                  /* [obj] */

    {
        unsigned char *data = NULL;
        size_t size = 0;
        if (load_resource(r, resolved, &data, &size) == 0 && data) {
            status = 200;
            duk_push_int(ctx, status);
            duk_put_prop_string(ctx, -2, "status");
            duk_push_string(ctx, "OK");
            duk_put_prop_string(ctx, -2, "statusText");
            duk_push_lstring(ctx, (const char *)data, (duk_size_t)size);
            duk_put_prop_string(ctx, -2, "responseText");
            duk_push_lstring(ctx, (const char *)data, (duk_size_t)size);
            duk_put_prop_string(ctx, -2, "response");
            free(data);
        } else if (r->fetch_hook && url && *url) {
            char *body = (char *)malloc(XHR_MAX);
            if (body) {
                body[0] = 0;
                status = r->fetch_hook(resolved, body, XHR_MAX, r->fetch_userdata);
                duk_push_int(ctx, status >= 0 ? status : 0);
                duk_put_prop_string(ctx, -2, "status");
                duk_push_string(ctx, status >= 0 ? "OK" : "");
                duk_put_prop_string(ctx, -2, "statusText");
                duk_push_string(ctx, status >= 0 ? body : "");
                duk_put_prop_string(ctx, -2, "responseText");
                duk_push_string(ctx, status >= 0 ? body : "");
                duk_put_prop_string(ctx, -2, "response");
                free(body);
            }
        } else {
            duk_push_int(ctx, 0);
            duk_put_prop_string(ctx, -2, "status");
            duk_push_string(ctx, "");
            duk_put_prop_string(ctx, -2, "statusText");
            duk_push_string(ctx, "");
            duk_put_prop_string(ctx, -2, "responseText");
            duk_push_string(ctx, "");
            duk_put_prop_string(ctx, -2, "response");
        }
    }
    duk_push_int(ctx, 4);
    duk_put_prop_string(ctx, -2, "readyState");

    if (r->js) {
        char note[VW_CONSOLE_LINE];
        snprintf(note, sizeof(note), "xhr %d %.180s", status, resolved);
        js_console_add(r->js, "hint", note);
    }
    duk_pop(ctx);                                  /* [] */

    js_call_handler(r, obj_idx, "onreadystatechange");
    js_call_handler(r, obj_idx, status >= 0 ? "onload" : "onerror");
}

static duk_ret_t xhr_send(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    duk_push_this(ctx);                            /* [this] */
    duk_get_prop_string(ctx, -1, "_async");
    if (r && r->js && !duk_to_boolean(ctx, -1)) {
        duk_pop(ctx);                              /* [this] */
        xhr_complete(r, duk_get_top_index(ctx));
        duk_pop(ctx);
        return 0;
    }
    duk_pop(ctx);
    duk_get_global_string(ctx, "__vw_xhr_queue");  /* [this, q] */
    if (duk_is_array(ctx, -1)) {
        duk_dup(ctx, -2);
        duk_put_prop_index(ctx, -2, (duk_uarridx_t)duk_get_length(ctx, -2));
    }
    duk_pop(ctx);
    duk_pop(ctx);
    return 0;
}

static duk_ret_t xhr_abort(duk_context *ctx) {
    duk_push_this(ctx);
    duk_push_int(ctx, 0);
    duk_put_prop_string(ctx, -2, "readyState");
    duk_pop(ctx);
    return 0;
}

static duk_ret_t xhr_ctor(duk_context *ctx) {
    duk_push_this(ctx);
    /* Real prototype chain: feature checks like
     * `"response" in XMLHttpRequest.prototype` are everywhere in the wild
     * (GameMaker's loader does exactly that), and a missing .prototype made
     * them throw "TypeError: unexpected type" instead of answering false. */
    duk_push_current_function(ctx);
    duk_get_prop_string(ctx, -1, "prototype");
    duk_set_prototype(ctx, -3);        /* this.__proto__ = ctor.prototype */
    duk_pop(ctx);                      /* the constructor */

    duk_push_int(ctx, 0);
    duk_put_prop_string(ctx, -2, "readyState");
    duk_push_int(ctx, 0);
    duk_put_prop_string(ctx, -2, "status");
    duk_push_string(ctx, "");
    duk_put_prop_string(ctx, -2, "responseText");
    duk_push_string(ctx, "");
    duk_put_prop_string(ctx, -2, "response");
    duk_push_string(ctx, "text");
    duk_put_prop_string(ctx, -2, "responseType");
    duk_pop(ctx);
    return 0;
}

static duk_ret_t js_fetch(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    CwvJs *js = (r && r->js) ? r->js : NULL;
    const char *url = duk_safe_to_string(ctx, 0);
    char *body = NULL;
    int status = -1;

    /* Chrome shape: fetch(url) returns a Promise resolving to a Response
       {ok, status, text()}.  The legacy fetch(url, callback) trampoline is
       kept for pages already written against it. */
    int legacy = duk_is_function(ctx, 1);
    /* Resolve relative URLs against the page base like every browser;
       the hook only ever sees absolute URLs otherwise. */
    { char full[1024];
      if (url && url[0] && url[0] != '/' && strncmp(url, "http://", 7) != 0 &&
          strncmp(url, "https://", 8) != 0 && strncmp(url, "file://", 7) != 0 &&
          strncmp(url, "app0:", 5) != 0 && r && r->base_url[0]) {
          resolve_url(r->base_url, url, full, sizeof(full));
          duk_push_string(ctx, full);
          duk_replace(ctx, 0);
          url = duk_safe_to_string(ctx, 0);
      }
    }
    if (!legacy) return js_fetch_promise(ctx, r, js, url);
    body = (char *)malloc(JS_FETCH_MAX);
    if (!body) {                       /* OOM: fail gracefully, no throw */
        if (js) js_console_add(js, "warn", "fetch: out of memory");
        duk_dup(ctx, 1);
        duk_push_int(ctx, -1);
        duk_push_string(ctx, "");
        if (duk_pcall(ctx, 2) != DUK_EXEC_SUCCESS) duk_pop(ctx);
        duk_push_false(ctx);
        return 1;
    }
    if (r && r->fetch_hook) {
        status = r->fetch_hook(url, body, JS_FETCH_MAX, r->fetch_userdata);
        if (status < 0) body[0] = 0;   /* on failure the body is undefined */
    } else if (js) {
        js_console_add(js, "warn",
            "fetch: no network backend registered on this host; "
            "returning failure");
    }
    /* run the callback via duk_pcall so a throwing callback cannot crash */
    duk_dup(ctx, 1);
    duk_push_int(ctx, (duk_int_t)status);
    duk_push_string(ctx, (status >= 0) ? body : "");
    if (duk_pcall(ctx, 2) != DUK_EXEC_SUCCESS) {
        if (js) {
            const char *msg = duk_safe_to_string(ctx, -1);
            js_console_add(js, "error", msg ? msg : "fetch callback error");
        }
        duk_pop(ctx);
    }
    free(body);                        /* duk_push_string already copied it */
    duk_push_boolean(ctx, status >= 0);
    return 1;
}

static const JsFn JS_CONSOLE_METHODS[] = {
    { "log",   js_console_log },
    { "info",  js_console_info },
    { "warn",  js_console_warn },
    { "error", js_console_error },
};

/* (103) document.createElement().  The GameMaker HTML5 runtime builds its
 * surfaces and overlays this way before it draws anything, so a missing
 * createElement stops the whole game.
 *
 * A created canvas becomes a real node in the node array (that is where a
 * canvas backing store lives) but is flagged `detached`, so layout and paint
 * skip it: it behaves like an offscreen surface, which is what the runtime
 * wants.  Other tags get a detached node too, so style/setAttribute/
 * appendChild/onclick work the same way on all of them. */
static duk_ret_t js_doc_create_element(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    const char *tag = duk_safe_to_string(ctx, 0);
    int idx;
    CwvNode *n;
    if (!r || !tag) { duk_push_null(ctx); return 1; }
    if (r->node_count >= VW_MAX_NODES) { duk_push_null(ctx); return 1; }
    idx = r->node_count++;
    n = &r->nodes[idx];
    memset(n, 0, sizeof(*n));
    snprintf(n->tag, sizeof(n->tag), "%s", tag);
    n->detached = 1;
    n->font_size = 16.0f;
    n->color = 0xFF000000u;
    if (ci_eq(tag, "canvas")) {
        /* Chrome's defaults: 300x150, and the 2D context works immediately */
        n->is_canvas = 1;
        n->canvas_width = 300;
        n->canvas_height = 150;
    }
    js_push_element(ctx, idx);
    return 1;
}

static const JsFn JS_DOCUMENT_METHODS[] = {
    { "createElement",      js_doc_create_element },
    { "getElementById",     js_doc_get_element_by_id },
    { "querySelector",     js_doc_query_selector },
    { "querySelectorAll",  js_doc_query_selector_all },
    { "location",           NULL },   /* replaced by the location object below */
};


/* ==========================================================================
 * (86) canvas.toDataURL() / toBlob()
 *
 * A real PNG encoder (8-bit RGBA, filter 0, stored DEFLATE blocks) so an
 * editor like Piskel Sharp can export artwork without a browser.  Stored
 * blocks keep the encoder tiny and allocation-free; the trade is size, which
 * is fine for one-shot exports.
 * ========================================================================*/
static unsigned long js_png_crc_table[256];
static int js_png_crc_ready = 0;

static void js_png_crc_init(void) {
    unsigned long c;
    int n, k;
    if (js_png_crc_ready) return;
    for (n = 0; n < 256; n++) {
        c = (unsigned long)n;
        for (k = 0; k < 8; k++) c = (c & 1) ? 0xedb88320UL ^ (c >> 1) : c >> 1;
        js_png_crc_table[n] = c;
    }
    js_png_crc_ready = 1;
}

static unsigned js_png_crc(const unsigned char *buf, size_t len, unsigned crc) {
    size_t i;
    for (i = 0; i < len; i++) crc = js_png_crc_table[(crc ^ buf[i]) & 0xffu] ^ (crc >> 8);
    return crc;
}

static unsigned js_png_adler(const unsigned char *buf, size_t len) {
    unsigned a = 1, b = 0;
    size_t i;
    for (i = 0; i < len; i++) { a = (a + buf[i]) % 65521u; b = (b + a) % 65521u; }
    return (b << 16) | a;
}

static void js_png_put32(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);  p[3] = (unsigned char)v;
}

/* Build a PNG in `out` (malloc'd).  Returns the byte count or 0. */
static size_t js_png_encode(const unsigned char *rgba, int width, int height,
                            unsigned char **out) {
    size_t row = (size_t)width * 4u + 1u;
    size_t raw = row * (size_t)height;
    size_t blocks = (raw + 65534u) / 65535u;
    size_t idat = 2u + raw + blocks * 5u + 4u;         /* zlib + stored blocks */
    size_t total = 8u + (12u + 13u) + (12u + idat) + 12u;
    unsigned char *buf = (unsigned char *)malloc(total);
    unsigned char *p;
    unsigned crc;
    size_t off = 0, left;
    if (!buf) return 0;
    js_png_crc_init();
    memcpy(buf, "\x89PNG\r\n\x1a\n", 8);
    p = buf + 8;
    js_png_put32(p, 13); js_png_put32(p + 4, 0x49484452u); /* IHDR */
    js_png_put32(p + 8, (unsigned)width);
    js_png_put32(p + 12, (unsigned)height);
    p[16] = 8; p[17] = 6; p[18] = 0; p[19] = 0; p[20] = 0;
    crc = js_png_crc(p + 4, 17, 0xffffffffu) ^ 0xffffffffu;
    js_png_put32(p + 21, crc);
    off = 8u + 12u + 13u;
    p = buf + off;
    js_png_put32(p, (unsigned)idat);
    js_png_put32(p + 4, 0x49444154u);                  /* IDAT */
    p += 8;
    p[0] = 0x78; p[1] = 0x01; p += 2;                  /* zlib, no dict */
    /* stored deflate blocks over the filtered scanlines */
    left = raw;
    {
        size_t src = 0;
        while (left > 0) {
            size_t n = left > 65535u ? 65535u : left;
            p[0] = (unsigned char)(left == n ? 1 : 0);
            p[1] = (unsigned char)(n & 0xffu);
            p[2] = (unsigned char)(n >> 8);
            p[3] = (unsigned char)(~n & 0xffu);
            p[4] = (unsigned char)((~n >> 8) & 0xffu);
            p += 5;
            /* the filtered stream is produced on the fly */
            {
                size_t i;
                for (i = 0; i < n; i++, src++) {
                    size_t ry = src / row, rx = src % row;
                    if (rx == 0) *p++ = 0;             /* filter type: none */
                    else *p++ = rgba[(ry * (size_t)width + (rx - 1) / 4u) * 4u + ((rx - 1) % 4u)];
                }
            }
            left -= n;
        }
    }
    {
        unsigned ad = js_png_adler(p - raw, raw);
        p[0] = (unsigned char)(ad >> 24); p[1] = (unsigned char)(ad >> 16);
        p[2] = (unsigned char)(ad >> 8);  p[3] = (unsigned char)ad;
        p += 4;
    }
    crc = js_png_crc(buf + off + 4, (size_t)(p - (buf + off + 8)) + 4u, 0xffffffffu) ^ 0xffffffffu;
    js_png_put32(p, crc);
    p += 4;
    js_png_put32(p, 0); js_png_put32(p + 4, 0x49454e44u);   /* IEND */
    js_png_put32(p + 8, 0xae426082u);
    p += 12;
    *out = buf;
    return (size_t)(p - buf);
}

static char *js_base64(const unsigned char *data, size_t len, size_t *out_len) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i, n = (len + 2u) / 3u * 4u;
    char *out = (char *)malloc(n + 1u);
    char *q = out;
    if (!out) return NULL;
    for (i = 0; i < len; i += 3) {
        unsigned v = (unsigned)data[i] << 16;
        if (i + 1 < len) v |= (unsigned)data[i + 1] << 8;
        if (i + 2 < len) v |= data[i + 2];
        *q++ = tbl[(v >> 18) & 63];
        *q++ = tbl[(v >> 12) & 63];
        *q++ = (i + 1 < len) ? tbl[(v >> 6) & 63] : '=';
        *q++ = (i + 2 < len) ? tbl[v & 63] : '=';
    }
    *q = 0;
    if (out_len) *out_len = n;
    return out;
}

static CwvNode *js_canvas_element_node(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    int idx = js_this_element(ctx);
    if (!r || idx < 0 || idx >= r->node_count || !r->nodes[idx].is_canvas) return NULL;
    if (!js_canvas_ensure(&r->nodes[idx])) return NULL;
    return &r->nodes[idx];
}

static duk_ret_t js_el_to_data_url(duk_context *ctx) {
    CwvNode *n = js_canvas_element_node(ctx);
    const char *type = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "image/png";
    unsigned char *png = NULL;
    size_t bytes, b64len = 0;
    char *b64;
    if (!n || !n->canvas_pixels || n->canvas_width <= 0 || n->canvas_height <= 0 ||
        (size_t)n->canvas_width * (size_t)n->canvas_height > 4u * 1024u * 1024u) {
        duk_push_string(ctx, "data:,");
        return 1;
    }
    if (type && strcmp(type, "image/png") && strcmp(type, "")) {
        duk_push_string(ctx, "data:,");      /* only PNG is encoded natively */
        return 1;
    }
    bytes = js_png_encode(n->canvas_pixels, n->canvas_width, n->canvas_height, &png);
    if (!bytes) { duk_push_string(ctx, "data:,"); return 1; }
    b64 = js_base64(png, bytes, &b64len);
    free(png);
    if (!b64) { duk_push_string(ctx, "data:,"); return 1; }
    {
        size_t need = 22u + b64len + 1u;
        char *url = (char *)malloc(need);
        if (!url) { free(b64); duk_push_string(ctx, "data:,"); return 1; }
        snprintf(url, need, "data:image/png;base64,%s", b64);
        free(b64);
        duk_push_string(ctx, url);
        free(url);
    }
    return 1;
}

static duk_ret_t js_el_to_blob(duk_context *ctx) {
    CwvNode *n = js_canvas_element_node(ctx);
    unsigned char *png = NULL;
    size_t bytes = 0;
    if (n && n->canvas_pixels)
        bytes = js_png_encode(n->canvas_pixels, n->canvas_width, n->canvas_height, &png);
    free(png);
    duk_push_object(ctx);
    duk_push_number(ctx, (double)bytes); duk_put_prop_string(ctx, -2, "size");
    duk_push_string(ctx, "image/png");   duk_put_prop_string(ctx, -2, "type");
    if (duk_is_function(ctx, 0)) {
        duk_dup(ctx, -1);
        if (duk_pcall(ctx, 1) != DUK_EXEC_SUCCESS) duk_pop(ctx);
    } else {
        duk_pop(ctx);
    }
    duk_push_null(ctx);
    return 1;
}

static const JsFn JS_ELEMENT_METHODS[] = {
    { "addEventListener",    js_el_add_event_listener },
    { "closest",             js_el_closest },
    { "matches",             js_el_matches },
    { "getContext",          js_el_get_context },
    { "getBoundingClientRect", js_el_get_bounding_client_rect },
    { "appendChild",         js_el_append_child },
    { "insertBefore",        js_el_insert_before },
    { "removeChild",         js_el_remove_child },
    { "setAttribute",        js_el_set_attribute },
    { "getAttribute",        js_el_get_attribute },
    { "removeAttribute",     js_el_remove_attribute },
    { "removeEventListener", js_el_remove_event_listener },
    { "toDataURL",           js_el_to_data_url },
    { "toBlob",              js_el_to_blob },
};

static const JsFn JS_GLOBAL_METHODS[] = {
    { "setTimeout",    js_set_timeout },
    { "setInterval",   js_set_interval },
    { "clearTimeout",  js_clear_timer },
    { "clearInterval", js_clear_timer },
    { "addEventListener",       js_global_add_event_listener },
    { "removeEventListener",    js_global_remove_event_listener },
    { "dispatchEvent",          js_global_dispatch_event },
    { "requestAnimationFrame",  js_request_animation_frame },
    { "cancelAnimationFrame",   js_cancel_animation_frame },
};

/* Register one table onto a JS object that is on top of the stack. */
static void js_register(duk_context *ctx, const JsFn *table, size_t count) {
    size_t i;
    for (i = 0; i < count; i++) {
        if (!table[i].fn) continue;   /* placeholder rows are filled later */
        duk_push_c_function(ctx, table[i].fn, DUK_VARARGS);
        duk_put_prop_string(ctx, -2, table[i].name);
    }
}

/* --------------------------------------------------------------------------
 * Audio() - one shared native playback channel, fed exclusively by CWA.
 * Native CWA assets are decoded by the shared PCM path on native ports.
 * ------------------------------------------------------------------------ */
static duk_ret_t js_audio_ctor(duk_context *ctx) {
    const char *src = duk_get_string_default(ctx, 0, "");
    duk_push_this(ctx);
    duk_push_string(ctx, src);
    duk_put_prop_string(ctx, -2, "src");
    duk_push_boolean(ctx, 0);
    duk_put_prop_string(ctx, -2, "loop");
    duk_push_number(ctx, 1.0);
    duk_put_prop_string(ctx, -2, "volume");
    duk_pop(ctx);
    return 0;
}

static duk_ret_t js_audio_play(duk_context *ctx) {
    CwvRenderer *r = js_get_renderer(ctx);
    const char *src;
    char resolved[1024];
    int loop, rc;
    double volume;
    duk_push_this(ctx);
    duk_get_prop_string(ctx, -1, "src");
    src = duk_get_string(ctx, -1);
    if (!src || !*src) {
        duk_pop_2(ctx);
        duk_push_boolean(ctx, 0);
        return 1;
    }
    duk_get_prop_string(ctx, -2, "loop");
    loop = duk_to_boolean(ctx, -1);
    duk_get_prop_string(ctx, -3, "volume");
    volume = duk_get_number_default(ctx, -1, 1.0);
    if (volume < 0.0) volume = 0.0;
    if (volume > 1.0) volume = 1.0;
    resolve_url(r ? r->base_url : "", src, resolved, sizeof(resolved));
    rc = r ? cwv_audio_play_url(r, resolved, loop, volume) : -1;
    if (rc != 0 && r) {
        char message[192];
        snprintf(message, sizeof(message), "Audio.play() failed (audio error %d): %.120s", rc, resolved);
        js_console_add_line(r, "error", message);
    }
    duk_pop_n(ctx, 4);
    duk_push_boolean(ctx, rc == 0);
    return 1;
}

static duk_ret_t js_audio_pause(duk_context *ctx) {
    (void)ctx; cwv_audio_pause(); return 0;
}
static duk_ret_t js_audio_stop(duk_context *ctx) {
    (void)ctx; cwv_audio_stop(); return 0;
}
static duk_ret_t js_audio_can_play_type(duk_context *ctx) {
    const char *type = duk_get_string_default(ctx, 0, "");
    if (strstr(type, "cwa")) duk_push_string(ctx, "maybe");
    else duk_push_string(ctx, "");
    return 1;
}

/* Build the whole JS API on a fresh context. */
static void js_install_api(duk_context *ctx, CwvRenderer *r) {
    size_t n;

    /* console */
    duk_push_object(ctx);
    js_register(ctx, JS_CONSOLE_METHODS,
                sizeof(JS_CONSOLE_METHODS) / sizeof(JS_CONSOLE_METHODS[0]));
    duk_put_global_string(ctx, "console");

    /* Audio constructor and its shared playback methods. */
    duk_push_c_function(ctx, js_audio_ctor, 1);
    duk_push_object(ctx);
    duk_push_c_function(ctx, js_audio_play, 0);
    duk_put_prop_string(ctx, -2, "play");
    duk_push_c_function(ctx, js_audio_pause, 0);
    duk_put_prop_string(ctx, -2, "pause");
    duk_push_c_function(ctx, js_audio_stop, 0);
    duk_put_prop_string(ctx, -2, "stop");
    duk_push_c_function(ctx, js_audio_can_play_type, 1);
    duk_put_prop_string(ctx, -2, "canPlayType");
    duk_put_prop_string(ctx, -2, "prototype");
    duk_put_global_string(ctx, "Audio");

    /* fetch(url, callback) - network for scripts, fails gracefully */
    duk_push_c_function(ctx, js_fetch, 2);
    duk_put_global_string(ctx, "fetch");
    /* (103/105) XMLHttpRequest (synchronous subset, see xhr_ctor).
     * Built with a prototype object so `in` checks and defineProperty work. */
    duk_push_c_function(ctx, xhr_ctor, DUK_VARARGS);
    duk_push_object(ctx);
    duk_push_string(ctx, "");   duk_put_prop_string(ctx, -2, "response");
    duk_push_string(ctx, "");   duk_put_prop_string(ctx, -2, "responseText");
    duk_push_int(ctx, 0);       duk_put_prop_string(ctx, -2, "status");
    duk_push_int(ctx, 0);       duk_put_prop_string(ctx, -2, "readyState");
    duk_push_string(ctx, "text"); duk_put_prop_string(ctx, -2, "responseType");
    duk_push_c_function(ctx, xhr_open, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "open");
    duk_push_c_function(ctx, xhr_send, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "send");
    duk_push_c_function(ctx, xhr_abort, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "abort");
    duk_put_prop_string(ctx, -2, "prototype");
    duk_put_global_string(ctx, "XMLHttpRequest");

    /* document + document.location.assign */
    duk_push_object(ctx);
    duk_push_object(ctx);                       /* location object */
    duk_push_c_function(ctx, js_doc_location_assign, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "assign");
    /* Chrome pages also set location.href = "page.html" to navigate.
       duk_def_prop expects [.., key, getter, setter] on the stack. */
    duk_push_string(ctx, "href");
    duk_push_c_function(ctx, js_location_href_get, 0);
    duk_push_c_function(ctx, js_location_href_set, 1);
    duk_def_prop(ctx, -4, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_HAVE_SETTER);
    duk_put_prop_string(ctx, -2, "location");   /* document.location = {...} */
    duk_push_c_function(ctx, js_location_part, 1);
    duk_put_global_string(ctx, "__cwvLocationPart");
    duk_push_c_function(ctx, js_alert, DUK_VARARGS);
    duk_put_global_string(ctx, "alert");
    duk_push_c_function(ctx, js_confirm, DUK_VARARGS);
    duk_put_global_string(ctx, "confirm");
    duk_push_c_function(ctx, js_prompt, DUK_VARARGS);
    duk_put_global_string(ctx, "prompt");
    duk_push_c_function(ctx, js_image_ctor, DUK_VARARGS);
    duk_put_global_string(ctx, "Image");

    n = sizeof(JS_DOCUMENT_METHODS) / sizeof(JS_DOCUMENT_METHODS[0]);
    { size_t i;
      for (i = 0; i < n; i++) {
        if (!JS_DOCUMENT_METHODS[i].fn) continue;
        duk_push_c_function(ctx, JS_DOCUMENT_METHODS[i].fn, DUK_VARARGS);
        duk_put_prop_string(ctx, -2, JS_DOCUMENT_METHODS[i].name);
      }
    }
    duk_put_global_string(ctx, "document");
    /* (105) document.URL / documentURI and the cheap identity fields.  The
     * GameMaker runtime reads document.URL.substring(0,5) during start-up;
     * undefined there stopped the boot. */
    duk_push_global_object(ctx);
    duk_get_prop_string(ctx, -1, "document");
    duk_push_string(ctx, (r ? r->base_url : ""));
    duk_put_prop_string(ctx, -2, "URL");
    duk_push_string(ctx, (r ? r->base_url : ""));
    duk_put_prop_string(ctx, -2, "documentURI");
    duk_push_string(ctx, "");           duk_put_prop_string(ctx, -2, "referrer");
    duk_push_string(ctx, "UTF-8");      duk_put_prop_string(ctx, -2, "characterSet");
    duk_push_string(ctx, "UTF-8");      duk_put_prop_string(ctx, -2, "charset");
    duk_push_string(ctx, "CSS1Compat"); duk_put_prop_string(ctx, -2, "compatMode");
    duk_push_string(ctx, "complete");   duk_put_prop_string(ctx, -2, "readyState");
    duk_pop_2(ctx);
    /* (105) install the location getters now that `document` is global */
    js_eval(r, "(function(){var loc=document.location;"
               "['protocol','host','hostname','port','pathname','search','hash','origin']"
               ".forEach(function(p){Object.defineProperty(loc,p,{"
               "get:function(){return __cwvLocationPart(p);},enumerable:true});});"
               "loc.toString=function(){return __cwvLocationPart('href');};})();");

    /* timers (globals need the global object pushed as their target) */
    duk_push_global_object(ctx);
    js_register(ctx, JS_GLOBAL_METHODS,
                sizeof(JS_GLOBAL_METHODS) / sizeof(JS_GLOBAL_METHODS[0]));
    duk_pop(ctx);

    /* window object (innerWidth/innerHeight values frozen at load time) */
    duk_push_object(ctx);
    duk_push_number(ctx, (double)r->width);
    duk_put_prop_string(ctx, -2, "innerWidth");
    duk_push_number(ctx, (double)r->height);
    duk_put_prop_string(ctx, -2, "innerHeight");
    duk_get_global_string(ctx, "Audio");
    duk_put_prop_string(ctx, -2, "Audio");
    /* (97) game-facing surface: performance.now() and devicePixelRatio */
    duk_push_object(ctx);                 /* [ win, perf ] */
    duk_push_c_function(ctx, js_performance_now, 0);
    duk_put_prop_string(ctx, -2, "now");
    duk_push_number(ctx, 0.0);
    duk_put_prop_string(ctx, -2, "timeOrigin");
    duk_dup(ctx, -1);                     /* [ win, perf, perf ] */
    duk_put_prop_string(ctx, -3, "performance");   /* win.performance = perf */
    duk_put_global_string(ctx, "performance");     /* global, pops perf */
    duk_push_number(ctx, 1.0);
    duk_put_prop_string(ctx, -2, "devicePixelRatio");
    duk_push_number(ctx, 1.0);            /* bare global, as in Chrome */
    duk_put_global_string(ctx, "devicePixelRatio");
    /* (99) localStorage */
    duk_push_object(ctx);
    duk_push_c_function(ctx, js_ls_get_item, 1);
    duk_put_prop_string(ctx, -2, "getItem");
    duk_push_c_function(ctx, js_ls_set_item, 2);
    duk_put_prop_string(ctx, -2, "setItem");
    duk_push_c_function(ctx, js_ls_remove_item, 1);
    duk_put_prop_string(ctx, -2, "removeItem");
    duk_push_c_function(ctx, js_ls_clear, 0);
    duk_put_prop_string(ctx, -2, "clear");
    duk_push_c_function(ctx, js_ls_key, 1);
    duk_put_prop_string(ctx, -2, "key");
    duk_push_c_function(ctx, js_ls_length, 0);
    duk_put_prop_string(ctx, -2, "length");
    duk_dup(ctx, -1);
    duk_put_prop_string(ctx, -3, "localStorage");
    duk_put_global_string(ctx, "localStorage");
    /* (101) CwvInput: what a mod needs to synthesise input the engine owns */
    duk_push_object(ctx);
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "pointerX");
    duk_push_number(ctx, 0.0); duk_put_prop_string(ctx, -2, "pointerY");
    duk_dup(ctx, -1);
    duk_put_prop_string(ctx, -3, "CwvInput");
    duk_put_global_string(ctx, "CwvInput");
    /* (99) event constructors, on window AND as bare globals (Chrome has
     * both, and shims call the bare name) */
    {
        static const char *ctors[] = {"Event", "KeyboardEvent", "CustomEvent"};
        size_t ci;
        for (ci = 0; ci < sizeof(ctors) / sizeof(ctors[0]); ci++) {
            duk_push_c_function(ctx, js_event_ctor, DUK_VARARGS);
            duk_dup(ctx, -1);
            duk_put_prop_string(ctx, -3, ctors[ci]);   /* window.<name> */
            duk_put_global_string(ctx, ctors[ci]);     /* bare global */
        }
    }
    /* (99) window.addEventListener / dispatchEvent and the event ctors */
    duk_push_c_function(ctx, js_global_add_event_listener, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "addEventListener");
    duk_push_c_function(ctx, js_global_remove_event_listener, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "removeEventListener");
    duk_push_c_function(ctx, js_global_dispatch_event, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "dispatchEvent");
    /* (96) DOMMatrix: getTransform() returns one, setTransform() takes one */
    duk_push_c_function(ctx, js_dom_matrix_ctor, DUK_VARARGS);
    duk_put_prop_string(ctx, -2, "DOMMatrix");
    /* (105) `window` IS the global object, as in a browser.
     *
     * It used to be a plain object registered under the name "window", which
     * breaks the single most common pattern in real code:
     *     window.ModKit = { ... };      // sets a property on the object
     *     ModKit.bootstrap(...)         // bare lookup -> ReferenceError
     * In a browser window.X and bare X are the same binding.  Copy the
     * properties built above onto the global object, then point window (and
     * self / globalThis) at the global object itself. */
    {
        duk_push_global_object(ctx);          /* [win, global] */
        duk_enum(ctx, -2, DUK_ENUM_OWN_PROPERTIES_ONLY);
        while (duk_next(ctx, -1, 1)) {        /* [win, global, enum, key, value] */
            duk_put_prop(ctx, -4);            /* global[key] = value */
        }
        duk_pop_2(ctx);                       /* enum, global */
        duk_push_global_object(ctx);
        duk_dup(ctx, -1);
        duk_put_global_string(ctx, "window");
        duk_dup(ctx, -1);
        duk_put_global_string(ctx, "self");
        duk_put_global_string(ctx, "globalThis");
    }
    duk_push_c_function(ctx, js_dom_matrix_ctor, DUK_VARARGS);
    duk_put_global_string(ctx, "DOMMatrix");

    /* Small navigator identity surface used by shared launch pages. This is
     * deliberately platform identity, not a claim of full browser UA/API
     * compatibility. */
    /* (96) Navigator parity.  Pages feature-detect on these before enabling
     * touch, offline or memory-heavy paths, so the values are honest about a
     * console: one logical core, a small memory budget, a real UA string. */
    duk_push_object(ctx);
    duk_push_string(ctx, cwv_platform_name());
    duk_put_prop_string(ctx, -2, "platform");
    duk_push_sprintf(ctx, "Mozilla/5.0 (CWebView; %s) CWebView/%s",
                     cwv_platform_name(), js_ua_version());
    duk_put_prop_string(ctx, -2, "userAgent");
    duk_push_string(ctx, "Mozilla"); duk_put_prop_string(ctx, -2, "appCodeName");
    duk_push_string(ctx, "Netscape"); duk_put_prop_string(ctx, -2, "appName");
    duk_push_sprintf(ctx, "5.0 (CWebView; %s)", cwv_platform_name());
    duk_put_prop_string(ctx, -2, "appVersion");
    duk_push_string(ctx, "Gecko"); duk_put_prop_string(ctx, -2, "product");
    duk_push_string(ctx, "CWebView"); duk_put_prop_string(ctx, -2, "vendor");
    duk_push_string(ctx, ""); duk_put_prop_string(ctx, -2, "vendorSub");
    duk_push_string(ctx, "en-US"); duk_put_prop_string(ctx, -2, "language");
    duk_push_array(ctx);
    duk_push_string(ctx, "en-US"); duk_put_prop_index(ctx, -2, 0);
    duk_put_prop_string(ctx, -2, "languages");
    duk_push_boolean(ctx, 1); duk_put_prop_string(ctx, -2, "onLine");
    duk_push_boolean(ctx, 0); duk_put_prop_string(ctx, -2, "cookieEnabled");
    duk_push_boolean(ctx, 0); duk_put_prop_string(ctx, -2, "webdriver");
    duk_push_null(ctx); duk_put_prop_string(ctx, -2, "doNotTrack");
    /* one logical core: there is no Worker implementation to spread over more */
    duk_push_int(ctx, 1); duk_put_prop_string(ctx, -2, "hardwareConcurrency");
    /* Chrome's floor is 0.25 GB; consoles really are memory constrained, so
     * pages should take their low-memory paths */
    duk_push_number(ctx, 0.25); duk_put_prop_string(ctx, -2, "deviceMemory");
    duk_push_int(ctx, js_platform_has_touch() ? 1 : 0);
    duk_put_prop_string(ctx, -2, "maxTouchPoints");
    duk_push_c_function(ctx, js_navigator_java_enabled, 0);
    duk_put_prop_string(ctx, -2, "javaEnabled");
    duk_put_global_string(ctx, "navigator");
    duk_push_global_object(ctx);
    duk_get_prop_string(ctx, -1, "navigator");
    duk_get_prop_string(ctx, -2, "window");
    duk_dup(ctx, -2);
    duk_put_prop_string(ctx, -2, "navigator");
    duk_pop(ctx);
    duk_pop(ctx);
    duk_pop(ctx);
    /* window.location, window.document and the bare `location` global all
       point at the same objects in Chrome; pages use them interchangeably.
       Stack trace is spelled out - a leaked frame here corrupts every
       later duk_put_global_string. */
    duk_push_global_object(ctx);               /* [ global ] */
    duk_get_prop_string(ctx, -1, "document"); /* [ g, document ] */
    duk_get_prop_string(ctx, -1, "location"); /* [ g, document, location ] */
    /* global.location = location (bare identifier form) */
    duk_dup(ctx, -1);                         /* [ g, doc, loc, loc ] */
    duk_put_prop_string(ctx, -4, "location");  /* pop -> [ g, doc, loc ] */
    duk_get_prop_string(ctx, -3, "window");   /* [ g, doc, loc, win ] */
    duk_dup(ctx, -3);                         /* [ g, doc, loc, win, doc ] */
    duk_put_prop_string(ctx, -2, "document");  /* win.document=doc; pop -> [ g, doc, loc, win ] */
    duk_dup(ctx, -2);                         /* [ g, doc, loc, win, loc ] */
    duk_put_prop_string(ctx, -2, "location");  /* win.location=loc; pop -> [ g, doc, loc, win ] */
    duk_pop(ctx);                              /* [ g, doc, loc ] */
    duk_pop_2(ctx);                            /* [ g ] */
    duk_pop(ctx);                              /* [ ] */

    /* hidden event/timer callback stores (plain JS objects) */
    duk_push_object(ctx);
    duk_put_global_string(ctx, "__vw_timers");
    duk_push_object(ctx);
    duk_put_global_string(ctx, "__vw_events");
    duk_push_array(ctx);                       /* (110) element wrapper cache */
    duk_put_global_string(ctx, "__vw_elems");
    duk_push_array(ctx);                       /* (112) pending XHR queue */
    duk_put_global_string(ctx, "__vw_xhr_queue");
    duk_push_object(ctx);                 /* (97) requestAnimationFrame store */
    duk_put_global_string(ctx, "__vw_raf");

    /* element prototype, stashed where js_push_element() can find it */
    duk_push_object(ctx);
    js_register(ctx, JS_ELEMENT_METHODS,
                sizeof(JS_ELEMENT_METHODS) / sizeof(JS_ELEMENT_METHODS[0]));

    /* standard-DOM accessors (textContent, value, style) on the prototype */
#define JS_DEF_ACCESSOR(NAME, GET, SET)                                    \
    do {                                                                   \
        duk_push_string(ctx, (NAME));                                      \
        duk_push_c_function(ctx, (GET), 0);                                \
        duk_push_c_function(ctx, (SET), 1);                                \
        duk_def_prop(ctx, -4, DUK_DEFPROP_HAVE_GETTER                      \
                                  | DUK_DEFPROP_HAVE_SETTER                \
                                  | DUK_DEFPROP_SET_CONFIGURABLE);         \
    } while (0)
    JS_DEF_ACCESSOR("textContent", js_prop_text_get,  js_prop_text_set);
    JS_DEF_ACCESSOR("value",       js_prop_value_get, js_prop_value_set);
    JS_DEF_ACCESSOR("className",  js_prop_class_get, js_prop_class_set);
    JS_DEF_ACCESSOR("hidden",      js_prop_hidden_get, js_prop_hidden_set);
    JS_DEF_ACCESSOR("src",         js_img_src_get, js_img_src_set);
    JS_DEF_ACCESSOR("width",       js_prop_canvas_width_get, js_prop_canvas_width_set);
    JS_DEF_ACCESSOR("height",      js_prop_canvas_height_get, js_prop_canvas_height_set);
#undef JS_DEF_ACCESSOR
    duk_push_string(ctx, "parentNode");       /* (107) getter-only */
    duk_push_c_function(ctx, js_el_parent_node, 0);
    duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_SET_CONFIGURABLE);
    duk_push_string(ctx, "nextSibling");
    duk_push_c_function(ctx, js_el_sibling, 0);
    duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_SET_CONFIGURABLE);
    duk_push_string(ctx, "previousSibling");
    duk_push_c_function(ctx, js_el_sibling, 0);
    duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_SET_CONFIGURABLE);
    duk_push_string(ctx, "naturalWidth");     /* (106) getter-only */
    duk_push_c_function(ctx, js_img_natural_get, 0);
    duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_SET_CONFIGURABLE);
    duk_push_string(ctx, "naturalHeight");
    duk_push_c_function(ctx, js_img_natural_get, 0);
    duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_SET_CONFIGURABLE);
    duk_push_string(ctx, "style");            /* getter-only: reading        */
    duk_push_c_function(ctx, js_prop_style_get, 0);   /* el.style builds it  */
    duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_SET_CONFIGURABLE);

    duk_push_global_stash(ctx);
    duk_swap(ctx, -2, -1);
    duk_put_prop_string(ctx, -2, DUK_HIDDEN_SYMBOL("element_proto"));
    duk_pop(ctx);

    /* (110) HTML*Element constructors.
     *
     * `x instanceof HTMLImageElement` is common feature detection and threw a
     * ReferenceError when the name did not exist.  Every wrapper shares
     * element_proto, so pointing each constructor's .prototype at it makes
     * instanceof answer true for elements, which is the useful answer here.
     * Canvas and img are indistinguishable to this test; code that relies on
     * the difference would need per-tag prototypes. */
    {
        static const char *const k_elem_ctors[] = {
            "HTMLElement", "Element", "Node", "HTMLImageElement",
            "HTMLCanvasElement", "HTMLVideoElement", "HTMLAudioElement",
            "HTMLDivElement", "HTMLScriptElement", "HTMLBodyElement"
        };
        size_t i;
        for (i = 0; i < sizeof(k_elem_ctors) / sizeof(k_elem_ctors[0]); i++) {
            duk_push_c_function(ctx, js_element_ctor_stub, DUK_VARARGS);
            duk_push_global_stash(ctx);
            duk_get_prop_string(ctx, -1, DUK_HIDDEN_SYMBOL("element_proto"));
            duk_remove(ctx, -2);
            duk_put_prop_string(ctx, -2, "prototype");
            duk_put_global_string(ctx, k_elem_ctors[i]);
        }
    }

    js_stash_renderer(ctx, r);
}

/* Create the JS context for a page (or the first eval). */
static int js_ensure_context(CwvRenderer *r) {
    duk_context *ctx;
    if (!r) return -1;
    if (r->js) return 0;
    r->js = calloc(1, sizeof(CwvJs));
    if (!r->js) return -1;
    ctx = duk_create_heap_default();
    if (!ctx) { free(r->js); r->js = NULL; return -1; }
    r->js->ctx = ctx;
    js_install_api(ctx, r);

    /* Let the ESM module inject its library prelude (Map/Set, Array.find,
     * String.padStart, ...) directly into the fresh context.  This runs
     * BEFORE any page script, so pages see the built-ins immediately. */
    if (r->prelude_hook) {
        const char *prelude = r->prelude_hook(r->prelude_userdata);
        if (prelude && prelude[0]) {
            if (duk_peval_string(ctx, prelude) != 0) {
                js_console_add(r->js, "error", "ESM prelude failed");
                duk_pop(ctx);
            } else {
                duk_pop(ctx);
            }
        }
    }
    return 0;
}

/* Register the ES6 library prelude hook (see renderer header). */
void js_set_prelude_hook(CwvRenderer *r, CwvJsPreludeFn fn,
                         void *userdata) {
    if (!r) return;
    r->prelude_hook = fn;
    r->prelude_userdata = userdata;
}

void js_set_fetch_hook(CwvRenderer *r, CwvFetchHook fn, void *userdata) {
    if (!r) return;
    r->fetch_hook = fn;
    r->fetch_userdata = userdata;
}

/* Register the ES6->ES5 source transformer (see renderer header).  The
 * hook is normally installed once at startup by main.c via the built-in
 * module is loaded; a NULL fn uninstalls it. */
/* case-insensitive compare for script type attributes */
static int js_ci_eq(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

void js_set_ts_transform(CwvRenderer *r, CwvSourceTransformFn fn,
                         void *userdata) {
    if (!r) return;
    r->ts_transform = fn;
    r->ts_transform_userdata = userdata;
}

void js_set_source_transform(CwvRenderer *r, CwvSourceTransformFn fn,
                             void *userdata) {
    if (!r) return;
    r->source_transform = fn;
    r->source_transform_userdata = userdata;
}

/* When a script fails to COMPILE, the usual cause (the "normal issue") is
 * modern syntax the ES6 transformer does not convert: class, async/await,
 * rest/spread, destructuring, default params, object shorthand...  Those
 * pass through untouched and Duktape answers with a bare "SyntaxError"
 * that gives no clue.  This scans the ORIGINAL source for the obvious
 * offenders and logs a hint line, so the in-app DevTools console names the
 * real problem instead of the same mystery error on every page load.
 * (A hint is only diagnostic: words inside strings can false-positive,
 * and it is never logged for runtime errors - those mean the script
 * compiled fine and the hint would mislead.) */
/* Does the ORIGINAL (pre-transform) source contain ES6 syntax that only the
 * transformer can convert?  Used when a script fails to compile: if
 * the answer is yes and the transformer never ran, it is not enabled. */
static int js_source_looks_es6(const char *src) {
    static const char *needles[] = {
        "let ", "const ", "=>", "`", "import ", "export ", " of ", NULL
    };
    size_t i;
    if (!src) return 0;
    for (i = 0; needles[i]; i++)
        if (strstr(src, needles[i])) return 1;
    return 0;
}

/* Detect object shorthand `{x, y}` (an object literal whose members are bare
 * identifiers, no `key: value` pairs).  The transformer does not convert it,
 * Duktape cannot parse it, and it never produced a hint before - which is
 * why "unterminated statement" stayed mysterious for shorthand-heavy pages.
 * This is a loose heuristic scan (strings skipped); false positives are
 * fine, it only powers a hint line. */
static int js_scan_object_shorthand(const char *src) {
    const char *p = src;
    int nest = 0;
    const char *body = NULL;
    if (!src) return 0;
    while (*p) {
        if (*p == '\'' || *p == '"' || *p == '`') {
            char q = *p++;
            while (*p && *p != q) p += (*p == '\\' && p[1]) ? 2 : 1;
            if (*p) p++;
            continue;
        }
        if (*p == '/' && p[1] == '/') { while (*p && *p != '\n') p++; continue; }
        if (*p == '{') {
            if (nest == 0) body = p + 1;
            nest++;
        } else if (*p == '}') {
            nest--;
            if (nest == 0 && body) {
                /* a shorthand body is only identifiers, commas, whitespace */
                const char *q = body;
                int ok = 0;
                while (q < p && (*q == ' ' || *q == '\t' || *q == '\n' ||
                                 *q == '\r' || *q == ','))
                    q++;
                if (q < p) {
                    ok = 1;
                    while (q < p) {
                        if (isalnum((unsigned char)*q) || *q == '_' || *q == '$')
                            q++;
                        else if (*q == ',' || *q == ' ' || *q == '\t' ||
                                 *q == '\n' || *q == '\r')
                            q++;
                        else { ok = 0; break; }
                    }
                }
                if (ok) return 1;
                body = NULL;
            }
        }
        p++;
    }
    return 0;
}

/* A script failed to COMPILE.  Say ONE clear, actionable thing: what modern
 * construct the ESM module does not convert, and what it does convert.
 * (Only ever called for compile failures - a runtime error means the script
 * compiled fine and this hint would mislead.) */
static void js_syntax_hint(CwvJs *js, const char *src) {
    static const struct { const char *needle; const char *what; } checks[] = {
        { "class ",     "class" },
        { "async ",     "async/await" },
        { "await ",     "async/await" },
        { "function* ", "generators" },
        { "...",        "spread/rest (...)" },
        { "var {",      "object destructuring" },
        { "let {",      "object destructuring" },
        { "const {",    "object destructuring" },
    };
    size_t i;
    char line[VW_CONSOLE_LINE];
    if (!js || !src) return;
    for (i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
        if (strstr(src, checks[i].needle)) {
            snprintf(line, sizeof(line),
                     "hint: '%s' is ES6+ the ESM module does not convert yet "
                     "(it converts: let/const, arrows, template literals, "
                     "for..of, import/export) - rewrite or remove it",
                     checks[i].what);
            js_console_add(js, "hint", line);
            return;
        }
    }
    if (js_scan_object_shorthand(src)) {
        js_console_add(js, "hint",
            "hint: 'object shorthand {a, b}' is ES6+ the ESM module does not "
            "convert yet - write {a: a, b: b} instead");
        return;
    }
}

/* Run one piece of JS source; errors land in the console buffer.
 * If an ES6 transformer is registered, the source is converted first. */
/* ES7+ (2026-09-26 (47)): drain the prelude's Promise job queue.  The
 * async/await transform emits Promise chains whose callbacks are queued
 * by the ESM module's prelude; they run AFTER the current script (real
 * microtask semantics).  This calls the prelude-defined __vw_drain()
 * global - a no-op when no module/prelude is loaded, so the engine never
 * depends on the module being present. */
static void js_drain_jobs(CwvRenderer *r)
{
    duk_context *ctx;
    if (!js_is_active(r)) return;
    ctx = r->js->ctx;
    duk_push_global_object(ctx);
    duk_get_prop_string(ctx, -1, "__vw_drain");
    if (duk_is_function(ctx, -1)) {
        /* duk_pcall replaces the function slot with the result (or the
         * error object), so exactly ONE item is popped in both paths -
         * duk_pop_2 here underflowed the stack and Duktape aborted the
         * process (crash report 2026-09-26 (47), es6 gate). */
        duk_pcall(ctx, 0);
    }
    duk_pop(ctx);            /* drain value / pcall result */
    duk_pop(ctx);            /* global object */
}

/* TypeScript: run the stripper first (if registered), then hand the
 * JavaScript result to the normal ES6->run pipeline. Returns -3 when a
 * registered stripper refused the construct (already hinted). */
static int js_run_source_ex(CwvRenderer *r, const char *source,
                            const char *origin, int is_ts);

static int js_run_source(CwvRenderer *r, const char *source,
                         const char *origin) {
    return js_run_source_ex(r, source, origin, 0);
}

static int js_run_ts_source(CwvRenderer *r, const char *source,
                            const char *origin)
{
    char *stripped = NULL;
    int rc;
    if (r->ts_transform) {
        size_t n = strlen(source), cap = n * 4 + 4096;
        stripped = (char *)malloc(cap);
        if (stripped) {
            rc = r->ts_transform(source, stripped, cap,
                                 r->ts_transform_userdata);
            if (rc == 1) {
                rc = js_run_source_ex(r, stripped, origin, 0);
                free(stripped);
                return rc;
            }
            if (rc == -2) {   /* unsupported construct: honest hint */
                char line[VW_CONSOLE_LINE];
                snprintf(line, sizeof(line),
                         "%s: TypeScript construct this build cannot "
                         "convert (%s) - script skipped",
                         origin, stripped[0] ? stripped : "unknown");
                js_console_add(r->js, "error", line);
                free(stripped);
                return -1;
            }
            if (rc == -1) {   /* overflow: run the original */
                char line[VW_CONSOLE_LINE];
                snprintf(line, sizeof(line),
                         "%s: TypeScript conversion buffer exhausted - "
                         "running the original", origin);
                js_console_add(r->js, "warn", line);
            }
            /* rc == 0: no TypeScript syntax - run the original */
        }
    }
    if (stripped) free(stripped);
    return js_run_source_ex(r, source, origin, 0);
}

static int js_run_source_ex(CwvRenderer *r, const char *source,
                            const char *origin, int is_ts) {
    (void)is_ts;
    {
    duk_int_t rc;
    duk_int_t compile_rc;
    const char *original = source;   /* pre-transform, for diagnostics */
    char *es5 = NULL;
    int transformed = 0;             /* did the ESM module rewrite it? */
    if (!r || !r->js) return -1;
    if (r->source_transform && source && source[0]) {
        size_t n = strlen(source), cap = n * 6 + 4096;  /* room to expand */
        es5 = (char *)malloc(cap);
        if (es5) {
            if (r->source_transform(source, es5, cap,
                                    r->source_transform_userdata) == 1) {
                source = es5;
                transformed = 1;
            } else
                es5[0] = 0;   /* module says "not transformed": run original */
        }
    }
    duk_push_string(r->js->ctx, source);
    duk_push_string(r->js->ctx, origin);
    compile_rc = duk_pcompile(r->js->ctx, DUK_COMPILE_EVAL);
    if (compile_rc == DUK_ERR_NONE)
        rc = duk_pcall(r->js->ctx, 0);
    else
        rc = compile_rc;            /* compile failed: syntax error */
    if (rc != DUK_ERR_NONE) {
        js_report_error(r, origin);     /* (105) message + stack frames */
        duk_pop(r->js->ctx);
        /* Only SYNTAX errors get a hint; a runtime error means the script
         * compiled, so the hint would mislead. */
        if (compile_rc != DUK_ERR_NONE) {
            if (!transformed && js_source_looks_es6(original))
                js_console_add(r->js, "hint",
                    "hint: this script reached the engine as RAW ES6+ - the "
                    "ESM transformer did not convert it. Either the provider "
                    "is not enabled (check DevTools > Platform > ESM row) or "
                    "it answered 'cannot convert'; the engine itself is "
                    "ES5.1 only");
            else
                js_syntax_hint(r->js, source);
        }
        free(es5);                  /* (was leaked on the error path) */
        return -1;
    }
    duk_pop(r->js->ctx);
    free(es5);
    js_drain_jobs(r);   /* ES7+: run promise jobs queued by this script */
    return 0;
}

}

/* Public: evaluate JS right now (backend_eval).  Creates the context on
 * first use so eval works even on pages without <script>. */
int js_eval(CwvRenderer *r, const char *javascript) {
    if (!r || !javascript) return -1;
    if (js_ensure_context(r) < 0) return -1;
    return js_run_source(r, javascript, "eval");
}

/* (108) Diagnostics: how much scheduled work is outstanding.  A page whose
 * animation loop has silently stopped looks exactly like a page that draws
 * nothing, and this is what tells the two apart. */
int js_pending_raf(const CwvRenderer *r) {
    int slot, n = 0;
    if (!r || !r->js) return 0;
    for (slot = 0; slot < VW_MAX_RAF; slot++) if (r->js->raf[slot].active) n++;
    return n;
}

int js_pending_timers(const CwvRenderer *r) {
    int slot, n = 0;
    if (!r || !r->js) return 0;
    for (slot = 0; slot < VW_MAX_TIMERS; slot++) if (r->js->timers[slot].active) n++;
    return n;
}

int js_is_active(const CwvRenderer *r) {
    return r && r->js && r->js->ctx;
}

/* Public: harvest <script> blocks and run them.  Called at the end of
 * backend_load(); no-op when the page has no inline scripts. */
void js_harvest_and_run(CwvRenderer *r) {
    const char *p;
    int i;
    if (!r || !r->html) return;

    /* Scan for <script ...> ... </script> pairs.  External scripts (src=)
     * are announced and skipped in v1 (an external fetch would need the curl
     * path, which is available - see load_resource in cwv_backend.c -
     * but we keep the first JS version synchronous and local-only). */
    p = r->html;
    while (p && *p) {
        const char *open = strstr(p, "<script");
        const char *gt, *close;
        if (!open) break;
        gt = strchr(open, '>');
        if (!gt) break;
        close = strstr(gt + 1, "</script>");
        if (!close) break;
        {
            size_t n = (size_t)(close - gt - 1);
            char attrbuf[128];
            int is_ts_script = 0;
            const char *attrs = open + 7;              /* the "src..." part */
            size_t al = (size_t)(gt - attrs);
            if (al >= sizeof(attrbuf)) al = sizeof(attrbuf) - 1;
            memcpy(attrbuf, attrs, al);
            attrbuf[al] = 0;

            {
                char typebuf[64];
                const char *typ = NULL;
                if (find_attr(attrs, attrs + al, "type", typebuf,
                              sizeof(typebuf)) && typebuf[0])
                    typ = typebuf;
                is_ts_script =
                    (typ && (js_ci_eq(typ, "text/typescript") ||
                             js_ci_eq(typ, "application/typescript") ||
                             js_ci_eq(typ, "module/typescript")));
            }
            if (strstr(attrbuf, "src=")) {
                /* EXTERNAL SCRIPT: load the file (file:/// inside the VPK,
                   or http(s) via the curl cache - the same loader as images
                   and stylesheets) and run it through the same source path
                   (so the ESM module's transform applies here too). */
                char src[1024];
                if (find_attr(attrs, attrs + al, "src", src, sizeof(src)) &&
                    src[0]) {
                    char url[1024];
                    resolve_url(r->base_url, src, url, sizeof(url));
                    unsigned char *data = NULL;
                    size_t sz = 0;
                    if (!r->js) js_ensure_context(r);
                    if (r->js && load_resource(r, url, &data, &sz) == 0) {
                        char origin[256];
                        data[sz] = 0;   /* text: NUL-terminate */
                        /* src can be up to ~1KB; cap the copy so the
                           warning-free bound is guaranteed ("<script "
                           + 220 chars + ">\" + NUL fits the 256 origin) */
                        snprintf(origin, sizeof(origin), "<script %.220s>",
                                 strrchr(src, '/') ? strrchr(src, '/') + 1
                                                   : src);
                        {
                            size_t sl = strlen(src);
                            int src_ts = (sl > 3 &&
                                          js_ci_eq(src + sl - 3, ".ts"));
                            if (src_ts || is_ts_script)
                                js_run_ts_source(r, (const char *)data, origin);
                            else
                                js_run_source(r, (const char *)data, origin);
                        }
                        free(data);
                    } else if (r->js) {
                        char line[VW_CONSOLE_LINE];
                        snprintf(line, sizeof(line),
                                 "error: cannot load script %.200s", src);
                        js_console_add(r->js, "error", line);
                    }
                }
            } else if (n > 0) {
                /* Inline script: copy the source and remember it. */
                if (!r->js) js_ensure_context(r);
                if (is_ts_script) {
                    if (!r->js) js_ensure_context(r);
                    if (r->js && !r->ts_transform) {
                        char line[VW_CONSOLE_LINE];
                        snprintf(line, sizeof(line),
                                 "TypeScript script with no TS provider "
                                 "loaded - skipping");
                        js_console_add(r->js, "error", line);
                    } else if (r->js) {
                        char *copy = (char *)malloc(n + 1);
                        if (copy) {
                            memcpy(copy, gt + 1, n);
                            copy[n] = 0;
                            js_run_ts_source(r, copy, "<script ts>");
                            free(copy);
                        }
                    }
                } else if (r->js && r->js->script_count < VW_MAX_SCRIPTS) {
                    char *copy = malloc(n + 1);
                    if (copy) {
                        memcpy(copy, gt + 1, n);
                        copy[n] = 0;
                        r->js->scripts[r->js->script_count++] = copy;
                    }
                }
            }
        }
        p = close + 9;
    }
    if (!r->js) return;   /* page had no usable inline scripts */

    /* (105) document.body / head / documentElement.  The node model is flat,
     * so these are the element wrappers for the matching nodes; without them
     * `document.body.style...` - the first thing GameMaker's start-up does
     * after its warnings - throws. */
    {
        int body_idx = -1, head_idx = -1;
        for (i = 0; i < r->node_count; i++) {
            if (!strcmp(r->nodes[i].tag, "body")) { if (body_idx < 0) body_idx = i; }
            else if (!strcmp(r->nodes[i].tag, "head")) { if (head_idx < 0) head_idx = i; }
        }
        duk_push_global_object(r->js->ctx);
        duk_get_prop_string(r->js->ctx, -1, "document");
        if (body_idx < 0 && r->node_count > 0) body_idx = 0;  /* flat model fallback */
        /* (107) pages often have no explicit <head> node here; the runtime
         * appends to document.head, and an undefined head threw. */
        if (head_idx < 0) head_idx = body_idx;
        if (body_idx >= 0) {
            js_push_element(r->js->ctx, body_idx);
            duk_put_prop_string(r->js->ctx, -2, "body");
            js_push_element(r->js->ctx, body_idx);
            duk_put_prop_string(r->js->ctx, -2, "documentElement");
        }

        if (head_idx >= 0) {
            js_push_element(r->js->ctx, head_idx);
            duk_put_prop_string(r->js->ctx, -2, "head");
        }
        duk_pop_2(r->js->ctx);
    }

    for (i = 0; i < r->js->script_count; i++) {
        char origin[32];
        snprintf(origin, sizeof(origin), "<script #%d>", i + 1);
        js_run_source(r, r->js->scripts[i], origin);
    }

    /* (105) Document lifecycle.  Nothing in the engine ever fired load
     * events, so any page that starts work from window.onload - which is how
     * the GameMaker HTML5 runtime boots - silently did nothing.  Both events
     * fire here, after every script has run, which is the order a browser
     * uses for a page with no deferred work. */
    duk_push_global_object(r->js->ctx);
    duk_get_prop_string(r->js->ctx, -1, "document");
    if (duk_is_object(r->js->ctx, -1)) {
        duk_push_string(r->js->ctx, "complete");
        duk_put_prop_string(r->js->ctx, -2, "readyState");
    }
    duk_pop_2(r->js->ctx);
    js_dispatch(r, -1, "DOMContentLoaded", NULL, NULL, 0, 0.0, 0.0, 0);
    js_dispatch(r, -1, "load", NULL, NULL, 0, 0.0, 0.0, 0);
}

/* Public: fire due timers.  Called once per frame from backend_update(). */
void js_tick(CwvRenderer *r) {
    unsigned long long now;
    int slot;
    if (!js_is_active(r)) return;
    now = js_now_ms();
    for (slot = 0; slot < VW_MAX_TIMERS; slot++) {
        if (!r->js->timers[slot].active) continue;
        if (r->js->timers[slot].next_ms > now) continue;

        /* Fetch and call the callback stored under the timer's key. */
        duk_push_global_object(r->js->ctx);
        duk_get_prop_string(r->js->ctx, -1, "__vw_timers");
        duk_get_prop_string(r->js->ctx, -1, r->js->timers[slot].fn_key);
        if (duk_is_function(r->js->ctx, -1)) {
            if (duk_pcall(r->js->ctx, 0) != DUK_EXEC_SUCCESS) {
                char where[64];
                snprintf(where, sizeof(where), "timer %d", slot);
                js_report_error(r, where);   /* (105) */
            }
            duk_pop(r->js->ctx);
        } else {
            duk_pop(r->js->ctx);
        }
        duk_pop_2(r->js->ctx);

        if (r->js->timers[slot].is_interval)
            r->js->timers[slot].next_ms = now + r->js->timers[slot].period;
        else
            r->js->timers[slot].active = 0;
    }
    /* (112) XHR requests sent this frame complete now. */
    duk_get_global_string(r->js->ctx, "__vw_xhr_queue");
    if (duk_is_array(r->js->ctx, -1)) {
        int n = (int)duk_get_length(r->js->ctx, -1), i;
        duk_push_array(r->js->ctx);
        duk_dup(r->js->ctx, -1);
        duk_put_global_string(r->js->ctx, "__vw_xhr_queue");   /* fresh */
        for (i = 0; i < n; i++) {
            duk_get_prop_index(r->js->ctx, -2, (duk_uarridx_t)i);
            if (duk_is_object(r->js->ctx, -1)) {
                int idx = duk_get_top_index(r->js->ctx);
                xhr_complete(r, idx);
            }
            duk_pop(r->js->ctx);
        }
        duk_pop_2(r->js->ctx);
    } else {
        duk_pop(r->js->ctx);
    }

    /* (109) Image load events queued by img.src this frame. */
    while (r->js->img_pending_count > 0) {
        int idx_slot = --r->js->img_pending_count;
        int idx = r->js->img_pending[idx_slot];
        if (idx < 0 || idx >= r->node_count) continue;
        js_push_element(r->js->ctx, idx);
        js_call_handler(r, -1, r->js->img_pending_type[idx_slot]);
        duk_pop(r->js->ctx);
    }

    /* (97) requestAnimationFrame callbacks run once per rendered frame.
     * `active` is cleared BEFORE the call so a callback that re-registers
     * (the usual game-loop pattern) gets a fresh slot and is not called
     * twice in one frame. */
    {
        int slot;
        for (slot = 0; slot < VW_MAX_RAF; slot++) {
            if (!r->js->raf[slot].active) continue;
            r->js->raf[slot].active = 0;
            duk_push_global_object(r->js->ctx);
            duk_get_prop_string(r->js->ctx, -1, "__vw_raf");
            duk_get_prop_string(r->js->ctx, -1, r->js->raf[slot].fn_key);
            if (duk_is_function(r->js->ctx, -1)) {
                duk_push_number(r->js->ctx, (double)now);
                if (duk_pcall(r->js->ctx, 1) != DUK_EXEC_SUCCESS) {
                    char line[VW_CONSOLE_LINE];
                    snprintf(line, sizeof(line), "requestAnimationFrame: %s",
                             duk_safe_to_string(r->js->ctx, -1));
                    js_console_add(r->js, "error", line);
                }
                duk_pop(r->js->ctx);
            } else {
                duk_pop(r->js->ctx);
            }
            duk_pop_2(r->js->ctx);
        }
    }
    /* ES7+ (47): promise chains resolved by a timer callback run now,
     * not one frame late. */
    js_drain_jobs(r);
}

/* Public: does this node have an "activate" listener?  (Cheap check used
 * by the C input code to decide between the JS path and the default path.) */
int js_has_listener(const CwvRenderer *r, int node_index) {
    int i;
    if (!js_is_active(r)) return 0;
    for (i = 0; i < r->js->listener_count; i++)
        if (r->js->listeners[i].node_index == node_index) return 1;
    return 0;
}

/* Public: run the node's "activate" listener, if any. */
/* event.preventDefault(): flip a flag on the JS global so the C caller can
 * see whether any listener cancelled the default action (for example, a
 * link click that must NOT navigate). */
/* (99) stopPropagation: the engine has a single listener pass per event, so
 * there is no bubble phase to stop - accepting the call keeps handlers that
 * use it working instead of throwing. */
static duk_ret_t vw_event_stop_propagation(duk_context *ctx) {
    (void)ctx;
    return 0;
}

/* (105) Report a script error with its STACK, not just its message.
 *
 * duk_safe_to_string() gives "TypeError: unexpected type" and nothing else,
 * which is useless in a 3.4 MB bundle.  Duktape attaches `stack` to Error
 * objects, so pull it and collapse the frames onto one console line: the
 * console is a line buffer, and a frame per line would push real output out.
 *
 * Expects the error object on top of the stack and LEAVES it there: every
 * call site already pops it, and popping twice underflowed the duktape stack
 * (a fatal abort, not a caught error). */
static void js_report_error(CwvRenderer *r, const char *where) {
    duk_context *ctx = r->js->ctx;
    char line[VW_CONSOLE_LINE];
    size_t used;
    int first = 1;

    duk_get_prop_string(ctx, -1, "stack");
    if (!duk_is_string(ctx, -1)) {
        duk_pop(ctx);
        snprintf(line, sizeof(line), "%s: %s", where ? where : "script",
                 duk_safe_to_string(ctx, -1));
        js_console_add(r->js, "error", line);
        return;
    }
    {
        const char *stack = duk_get_string(ctx, -1);
        const char *p2 = stack;
        used = (size_t)snprintf(line, sizeof(line), "%s: ", where ? where : "script");
        while (*p2 && used + 4 < sizeof(line)) {
            if (*p2 == '\n') {
                /* frame separator; keep the trace readable in one line */
                if (!first) {
                    line[used++] = ' ';
                    line[used++] = '|';
                    line[used++] = ' ';
                    line[used] = 0;
                }
                first = 0;
                p2++;
                /* drop the leading whitespace of the next frame */
                while (*p2 == ' ' || *p2 == '\t') p2++;
                continue;
            }
            line[used++] = *p2++;
            line[used] = 0;
        }
        if (*p2) {                      /* truncated: say so, do not lie */
            if (used + 4 < sizeof(line)) {
                memcpy(line + used, "...", 4);
            }
        }
    }
    duk_pop(ctx);                      /* the stack property only */
    js_console_add(r->js, "error", line);
}

static duk_ret_t vw_event_prevent_default(duk_context *ctx) {
    duk_push_global_object(ctx);
    duk_push_true(ctx);
    duk_put_prop_string(ctx, -2, "__vw_pd");
    duk_pop(ctx);
    return 0;
}

/* ---- (99) public dispatch API -------------------------------------------
 * Ports call these; nothing here knows about SDL, WPAD or libvita2d.  A mod
 * shim can also reach the same path from JS with dispatchEvent(). */
int cwv_js_dispatch_key(CwvRenderer *r, const char *key, const char *code,
                        int key_code, int down) {
    int handled;
    if (!js_is_active(r)) return 0;
    handled = js_dispatch(r, -1, down ? "keydown" : "keyup",
                          key, code, key_code, 0.0, 0.0, 0);
    /* legacy handlers that only listen for keypress still work */
    if (down && key && key[0] && (unsigned char)key[0] >= 0x20)
        js_dispatch(r, -1, "keypress", key, code, key_code, 0.0, 0.0, 0);
    return handled;
}

int cwv_js_dispatch_pointer(CwvRenderer *r, const char *type, double x, double y) {
    if (!js_is_active(r)) return 0;
    /* (101) remember the cursor for mods: a mod that maps A -> click needs to
     * know WHERE the cursor is, and the engine owns the cursor. */
    duk_push_global_object(r->js->ctx);
    duk_get_prop_string(r->js->ctx, -1, "CwvInput");
    if (duk_is_object(r->js->ctx, -1)) {
        duk_push_number(r->js->ctx, x);
        duk_put_prop_string(r->js->ctx, -2, "pointerX");
        duk_push_number(r->js->ctx, y);
        duk_put_prop_string(r->js->ctx, -2, "pointerY");
    }
    duk_pop_2(r->js->ctx);
    return js_dispatch(r, -1, type, NULL, NULL, 0, x, y, 0);
}

/* Universal console-button mapping: one table, every port.  Games that ship a
 * keyboard control scheme work unchanged, and the ModKit shim gets the same
 * keys a browser would send. */
struct CwvConsoleKey { int button; const char *key; const char *code; int key_code; };
static const struct CwvConsoleKey k_console_keys[] = {
    { CWV_CKEY_UP,     "ArrowUp",    "ArrowUp",    38 },
    { CWV_CKEY_DOWN,   "ArrowDown",  "ArrowDown",  40 },
    { CWV_CKEY_LEFT,   "ArrowLeft",  "ArrowLeft",  37 },
    { CWV_CKEY_RIGHT,  "ArrowRight", "ArrowRight", 39 },
    { CWV_CKEY_A,      "Enter",      "Enter",      13 },
    { CWV_CKEY_B,      "Escape",     "Escape",     27 },
    { CWV_CKEY_X,      "x",          "KeyX",       88 },
    { CWV_CKEY_Y,      "y",          "KeyY",       89 },
    { CWV_CKEY_L,      "q",          "KeyQ",       81 },
    { CWV_CKEY_R,      "e",          "KeyE",       69 },
    { CWV_CKEY_START,  "Enter",      "Enter",      13 },
    { CWV_CKEY_SELECT, "Tab",        "Tab",         9 },
    { CWV_CKEY_PLUS,   "+",          "Equal",     187 },
    { CWV_CKEY_MINUS,  "-",          "Minus",     189 },
    { CWV_CKEY_ONE,    "1",          "Digit1",     49 },
    { CWV_CKEY_TWO,    "2",          "Digit2",     50 }
};

/* (101) Raw console event: always raised, never translated.  A mod listens for
 * it and decides what the game should see, which is how irregular control
 * schemes are supported without the engine guessing. */
static void js_dispatch_console_raw(CwvRenderer *r, int button, int down) {
    int i;
    if (!js_is_active(r)) return;
    for (i = 0; i < r->js->listener_count; i++) {
        duk_context *ctx;
        if (r->js->listeners[i].node_index != -1) continue;
        if (strcmp(r->js->listeners[i].type, "cwvbutton")) continue;
        ctx = r->js->ctx;
        duk_push_global_object(ctx);
        duk_get_prop_string(ctx, -1, "__vw_events");
        duk_get_prop_string(ctx, -1, r->js->listeners[i].fn_key);
        if (duk_is_function(ctx, -1)) {
            duk_push_object(ctx);
            duk_push_string(ctx, "cwvbutton");
            duk_put_prop_string(ctx, -2, "type");
            duk_push_int(ctx, button);
            duk_put_prop_string(ctx, -2, "button");
            duk_push_boolean(ctx, down ? 1 : 0);
            duk_put_prop_string(ctx, -2, "down");
            duk_push_int(ctx, down ? 1 : 0);
            duk_put_prop_string(ctx, -2, "pressed");
            duk_push_c_function(ctx, vw_event_prevent_default, 0);
            duk_put_prop_string(ctx, -2, "preventDefault");
            if (duk_pcall(ctx, 1) != DUK_EXEC_SUCCESS) {
                char line[VW_CONSOLE_LINE];
                snprintf(line, sizeof(line), "cwvbutton listener: %s",
                         duk_safe_to_string(ctx, -1));
                js_console_add(r->js, "error", line);
            }
            duk_pop(ctx);
        } else {
            duk_pop(ctx);
        }
        duk_pop_2(ctx);
    }
}

int cwv_js_dispatch_console_key(CwvRenderer *r, int button, int down) {
    size_t i;
    if (!js_is_active(r)) return 0;
    js_dispatch_console_raw(r, button, down);
    /* The keyboard translation stays opt-in: it only suits games with ordinary
     * keyboard controls, and a mod handles everything else. */
    if (!cwv_key_shim_enabled()) return 0;
    for (i = 0; i < sizeof(k_console_keys) / sizeof(k_console_keys[0]); i++) {
        if (k_console_keys[i].button != button) continue;
        return cwv_js_dispatch_key(r, k_console_keys[i].key,
                                   k_console_keys[i].code,
                                   k_console_keys[i].key_code, down);
    }
    return 0;
}

/* Fire the element's "click"/"activate" listeners.  Each listener now
 * receives a small event object ({type:"click", defaultPrevented,
 * preventDefault()}) like a real browser.  Returns 1 when any listener
 * called event.preventDefault(). */
/* ---- (99) generic event dispatch ----------------------------------------
 * One builder for every event the engine raises, so click, key and pointer
 * events all reach listeners with the same shape a browser gives them.
 * node_index == -1 targets window/document listeners (what a mod shim uses). */
/* (101) Build one event object on the stack.  Shared by listener dispatch and
 * by the window.on<type> property handlers below. */
static void js_push_event(duk_context *ctx, int node_index, const char *type,
                          const char *key, const char *code, int key_code,
                          double cx, double cy, int repeat) {
    duk_push_object(ctx);
    duk_push_string(ctx, type);
    duk_put_prop_string(ctx, -2, "type");
    if (node_index >= 0) {
        js_push_element(ctx, node_index);
        duk_put_prop_string(ctx, -2, "target");
        js_push_element(ctx, node_index);
        duk_put_prop_string(ctx, -2, "currentTarget");
    }
    if (key) {
        duk_push_string(ctx, key);
        duk_put_prop_string(ctx, -2, "key");
        duk_push_string(ctx, code ? code : key);
        duk_put_prop_string(ctx, -2, "code");
        duk_push_int(ctx, key_code);
        duk_put_prop_string(ctx, -2, "keyCode");
        duk_push_int(ctx, key_code);
        duk_put_prop_string(ctx, -2, "which");
        duk_push_boolean(ctx, repeat ? 1 : 0);
        duk_put_prop_string(ctx, -2, "repeat");
    }
    if (cx != 0.0 || cy != 0.0) {
        duk_push_number(ctx, cx);
        duk_put_prop_string(ctx, -2, "clientX");
        duk_push_number(ctx, cy);
        duk_put_prop_string(ctx, -2, "clientY");
        duk_push_number(ctx, cx);
        duk_put_prop_string(ctx, -2, "pageX");
        duk_push_number(ctx, cy);
        duk_put_prop_string(ctx, -2, "pageY");
    }
    duk_push_boolean(ctx, 0);
    duk_put_prop_string(ctx, -2, "defaultPrevented");
    duk_push_c_function(ctx, vw_event_prevent_default, 0);
    duk_put_prop_string(ctx, -2, "preventDefault");
    duk_push_c_function(ctx, vw_event_stop_propagation, 0);
    duk_put_prop_string(ctx, -2, "stopPropagation");
}

static int js_dispatch(CwvRenderer *r, int node_index, const char *type,
                       const char *key, const char *code, int key_code,
                       double cx, double cy, int repeat) {
    int i, prevented = 0;
    if (!js_is_active(r)) return 0;
    /* (101) window.on<type> property handlers.  GameMaker's HTML5 runtime (and
     * plenty of older games) assign window.onkeydown rather than calling
     * addEventListener, so both paths have to fire. */
    if (node_index == -1) {
        char prop[32];
        snprintf(prop, sizeof(prop), "on%s", type);
        duk_push_global_object(r->js->ctx);
        duk_get_prop_string(r->js->ctx, -1, "window");
        if (duk_is_object(r->js->ctx, -1)) {
            duk_get_prop_string(r->js->ctx, -1, prop);
            if (duk_is_function(r->js->ctx, -1)) {
                js_push_event(r->js->ctx, node_index, type, key, code, key_code,
                              cx, cy, repeat);
                if (duk_pcall(r->js->ctx, 1) != DUK_EXEC_SUCCESS) {
                    char where[64];
                    snprintf(where, sizeof(where), "%s handler", prop);
                    js_report_error(r, where);   /* (105) with stack */
                }
                duk_pop(r->js->ctx);
            } else {
                duk_pop(r->js->ctx);
            }
        }
        duk_pop_2(r->js->ctx);
    }
    for (i = 0; i < r->js->listener_count; i++) {
        duk_context *ctx;
        if (r->js->listeners[i].node_index != node_index) continue;
        if (strcmp(r->js->listeners[i].type, type)) continue;
        ctx = r->js->ctx;
        duk_push_global_object(ctx);
        duk_get_prop_string(ctx, -1, "__vw_events");
        duk_get_prop_string(ctx, -1, r->js->listeners[i].fn_key);
        if (duk_is_function(ctx, -1)) {
            duk_push_global_object(ctx);
            duk_push_false(ctx);
            duk_put_prop_string(ctx, -2, "__vw_pd");
            duk_pop(ctx);

            duk_push_object(ctx);
            duk_push_string(ctx, type);
            duk_put_prop_string(ctx, -2, "type");
            if (node_index >= 0) {
                js_push_element(ctx, node_index);
                duk_put_prop_string(ctx, -2, "target");
                js_push_element(ctx, node_index);
                duk_put_prop_string(ctx, -2, "currentTarget");
            }
            if (key) {
                duk_push_string(ctx, key);
                duk_put_prop_string(ctx, -2, "key");
                duk_push_string(ctx, code ? code : key);
                duk_put_prop_string(ctx, -2, "code");
                duk_push_int(ctx, key_code);
                duk_put_prop_string(ctx, -2, "keyCode");
                duk_push_int(ctx, key_code);
                duk_put_prop_string(ctx, -2, "which");
                duk_push_boolean(ctx, repeat ? 1 : 0);
                duk_put_prop_string(ctx, -2, "repeat");
            }
            if (cx != 0.0 || cy != 0.0) {
                duk_push_number(ctx, cx);
                duk_put_prop_string(ctx, -2, "clientX");
                duk_push_number(ctx, cy);
                duk_put_prop_string(ctx, -2, "clientY");
                duk_push_number(ctx, cx);
                duk_put_prop_string(ctx, -2, "pageX");
                duk_push_number(ctx, cy);
                duk_put_prop_string(ctx, -2, "pageY");
            }
            duk_push_boolean(ctx, 0);
            duk_put_prop_string(ctx, -2, "defaultPrevented");
            duk_push_c_function(ctx, vw_event_prevent_default, 0);
            duk_put_prop_string(ctx, -2, "preventDefault");
            duk_push_c_function(ctx, vw_event_stop_propagation, 0);
            duk_put_prop_string(ctx, -2, "stopPropagation");
            if (duk_pcall(ctx, 1) != DUK_EXEC_SUCCESS) {
                char where[64];
                snprintf(where, sizeof(where), "%s listener", type);
                js_report_error(r, where);   /* (105) */
                duk_pop(ctx);
            } else {
                duk_pop(ctx);
                duk_push_global_object(ctx);
                duk_get_prop_string(ctx, -1, "__vw_pd");
                if (duk_to_boolean(ctx, -1)) prevented = 1;
                duk_pop(ctx);
            }
        } else {
            duk_pop(ctx);
        }
        duk_pop_2(ctx);
    }
    return prevented;
}

int js_notify_activate(CwvRenderer *r, int node_index) {
    int i, prevented = 0;
    if (!js_is_active(r)) return 0;
    for (i = 0; i < r->js->listener_count; i++) {
        if (r->js->listeners[i].node_index != node_index) continue;
        duk_context *ctx = r->js->ctx;
        duk_push_global_object(ctx);
        duk_get_prop_string(ctx, -1, "__vw_events");
        duk_get_prop_string(ctx, -1, r->js->listeners[i].fn_key);
        if (duk_is_function(ctx, -1)) {
            /* reset the preventDefault flag, then build the event object */
            duk_push_global_object(ctx);
            duk_push_false(ctx);
            duk_put_prop_string(ctx, -2, "__vw_pd");
            duk_pop(ctx);
            duk_push_object(ctx);
            duk_push_string(ctx, "click");
            duk_put_prop_string(ctx, -2, "type");
            /* Chrome handlers read event.target / event.currentTarget to
               learn WHICH element was clicked; without them every listener
               had to close over its element manually. */
            js_push_element(ctx, node_index);
            duk_put_prop_string(ctx, -2, "target");
            js_push_element(ctx, node_index);
            duk_put_prop_string(ctx, -2, "currentTarget");
            duk_push_false(ctx);
            duk_put_prop_string(ctx, -2, "defaultPrevented");
            duk_push_c_function(ctx, vw_event_prevent_default, 0);
            duk_put_prop_string(ctx, -2, "preventDefault");
            if (duk_pcall(ctx, 1) != DUK_EXEC_SUCCESS) {
                char line[VW_CONSOLE_LINE];
                snprintf(line, sizeof(line), "activate node %d: %s", node_index,
                         duk_safe_to_string(ctx, -1));
                js_console_add(r->js, "error", line);
                duk_pop(ctx);
            } else {
                duk_pop(ctx);
                duk_push_global_object(ctx);
                duk_get_prop_string(ctx, -1, "__vw_pd");
                if (duk_to_boolean(ctx, -1)) prevented = 1;
                duk_pop(ctx);
            }
        } else {
            duk_pop(ctx);
        }
        duk_pop_2(ctx);
    }
    return prevented;
}


/* Public: free the whole JS runtime (new page load / shutdown). */
void js_shutdown(CwvRenderer *r) {
    int i;
    if (!r || !r->js) return;
    if (r->js->ctx) duk_destroy_heap(r->js->ctx);
    for (i = 0; i < r->js->script_count; i++) free(r->js->scripts[i]);
    free(r->js);
    r->js = NULL;
}
