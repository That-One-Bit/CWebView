#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/cwv_renderer.h"

int main(int argc, char **argv) {
    CwvBackend backend;
    const CwvBackendOps *ops = cwv_backend_default_ops();
    CwvRenderer *renderer;
    int i, surface = -1, status = -1;
    char console[8192];
    memset(&backend, 0, sizeof(backend));
    cwv_platform_set_app_root("file:///canvas-smoke-test",
                              argc > 1 ? argv[1] : "canvas2d_smoke_fixture");
    if (ops->initialize(&backend, 640, 480) != 0) return 1;
    if (ops->load(&backend, "file:///canvas-smoke-test/canvas.html") != 0) {
        puts("FAIL: Canvas smoke page did not load");
        ops->shutdown(&backend);
        return 1;
    }
    renderer = (CwvRenderer *)backend.userdata;
    for (i = 0; i < renderer->node_count; i++) {
        if (!strcmp(renderer->nodes[i].id, "surface")) surface = i;
        if (!strcmp(renderer->nodes[i].id, "status")) status = i;
    }
    js_console_dump(renderer, console, sizeof(console));
    if (surface < 0 || !renderer->nodes[surface].is_canvas ||
        !renderer->nodes[surface].canvas_pixels) {
        printf("FAIL: Canvas smoke surface was not initialized (nodes=%d surface=%d)\n%s\n", renderer->node_count, surface, console);
        for (i = 0; i < renderer->node_count; i++) printf("node %d tag=%s id=%s canvas=%d\n", i, renderer->nodes[i].tag, renderer->nodes[i].id, renderer->nodes[i].is_canvas);
        ops->shutdown(&backend);
        return 1;
    }
    {
        int pass_text = -1;
        for (i = 0; i < renderer->node_count; i++)
            if (!strncmp(renderer->nodes[i].text, "PASS:", 5)) { pass_text = i; break; }
        if (status < 0 || pass_text < 0) {
            printf("FAIL: Canvas smoke page did not report PASS (status=%d)\n%s\n",
                   status, console);
            for (i = 0; i < renderer->node_count; i++)
                if (renderer->nodes[i].text[0]) printf("text node %d id=%s text=%s\n", i, renderer->nodes[i].id, renderer->nodes[i].text);
            ops->shutdown(&backend);
            return 1;
        }
        printf("Canvas smoke page: %s\n", renderer->nodes[pass_text].text);
    }
    ops->shutdown(&backend);
    return 0;
}
