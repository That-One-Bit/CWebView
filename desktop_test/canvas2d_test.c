#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/cwv_renderer.h"

int main(int argc, char **argv) {
    CwvBackend backend;
    const CwvBackendOps *ops = cwv_backend_default_ops();
    CwvRenderer *r;
    int i, found = -1;
    memset(&backend, 0, sizeof(backend));
    cwv_platform_set_app_root("file:///canvas-test",
                              argc > 1 ? argv[1] : "canvas2d_fixture");
    if (ops->initialize(&backend, 320, 240) != 0) return 1;
    if (ops->load(&backend, "file:///canvas-test/canvas.html") != 0) {
        puts("FAIL: fixture page did not load"); return 1;
    }
    r = (CwvRenderer *)backend.userdata;
    for (i = 0; i < r->node_count; i++)
        if (!strcmp(r->nodes[i].id, "surface")) { found = i; break; }
    if (found < 0 || !r->nodes[found].is_canvas || !r->nodes[found].canvas_pixels) {
        char console[4096];
        js_console_dump(r, console, sizeof(console));
        printf("FAIL: canvas backing store was not created (nodes=%d flag=%d pixels=%p)\n%s\n", r->node_count, found >= 0 ? r->nodes[found].is_canvas : -1, found >= 0 ? (void *)r->nodes[found].canvas_pixels : NULL, console);
        for (i = 0; i < r->node_count; i++) printf("node %d tag=%s id=%s canvas=%d\n", i, r->nodes[i].tag, r->nodes[i].id, r->nodes[i].is_canvas);
        return 1;
    }
    {
        int reset_index = -1;
        for (i = 0; i < r->node_count; i++)
            if (!strcmp(r->nodes[i].id, "resize-check")) { reset_index = i; break; }
        if (reset_index < 0 || !r->nodes[reset_index].canvas_pixels ||
            r->nodes[reset_index].canvas_clip_mask != NULL) {
            char console[4096];
            js_console_dump(r, console, sizeof(console));
            printf("FAIL: canvas resize did not reset its clipping state (index=%d pixels=%p clip=%p)\n%s\n", reset_index, reset_index >= 0 ? (void *)r->nodes[reset_index].canvas_pixels : NULL, reset_index >= 0 ? (void *)r->nodes[reset_index].canvas_clip_mask : NULL, console);
            return 1;
        }
        {
            const unsigned char *reset_pixel = r->nodes[reset_index].canvas_pixels +
                ((size_t)2 * r->nodes[reset_index].canvas_width + 2u) * 4u;
            if (reset_pixel[1] != 255 || reset_pixel[3] != 255) {
                printf("FAIL: drawing after resize remained clipped (%u,%u,%u,%u)\n",
                       reset_pixel[0], reset_pixel[1], reset_pixel[2], reset_pixel[3]);
                return 1;
            }
        }
    }
    {
        CwvNode *n = &r->nodes[found];
        const unsigned char *cleared = n->canvas_pixels;
        const unsigned char *painted = n->canvas_pixels + (size_t)3 * n->canvas_width * 4u + 3u * 4u;
        if (cleared[0] || cleared[1] || cleared[2] || cleared[3]) {
            puts("FAIL: clearRect did not clear the pixel"); return 1;
        }
        if (painted[0] != 0x12 || painted[1] != 0x34 || painted[2] != 0x56 || painted[3] != 255) {
            printf("FAIL: fillRect pixel was %u,%u,%u,%u\n", painted[0], painted[1], painted[2], painted[3]);
            return 1;
        }
        if (!n->canvas_dirty) { puts("FAIL: canvas was not marked dirty"); return 1; }
        {
            const unsigned char *stroke_edge = n->canvas_pixels + ((size_t)2 * n->canvas_width + 13u) * 4u;
            const unsigned char *stroke_inside = n->canvas_pixels + ((size_t)3 * n->canvas_width + 13u) * 4u;
            if (stroke_edge[0] != 0 || stroke_edge[1] != 255 || stroke_edge[2] != 0 || stroke_edge[3] != 255) {
                printf("FAIL: strokeRect edge pixel was %u,%u,%u,%u\n", stroke_edge[0], stroke_edge[1], stroke_edge[2], stroke_edge[3]);
                return 1;
            }
            if (stroke_inside[0] || stroke_inside[1] || stroke_inside[2] || stroke_inside[3]) {
                printf("FAIL: strokeRect filled its interior (%u,%u,%u,%u)\n", stroke_inside[0], stroke_inside[1], stroke_inside[2], stroke_inside[3]);
                return 1;
            }
        }
        {
            const unsigned char *triangle = n->canvas_pixels + ((size_t)7 * n->canvas_width + 22u) * 4u;
            const unsigned char *curve = n->canvas_pixels + ((size_t)13 * n->canvas_width + 3u) * 4u;
            const unsigned char *arc = n->canvas_pixels + ((size_t)16 * n->canvas_width + 22u) * 4u;
            const unsigned char *arc_center = n->canvas_pixels + ((size_t)16 * n->canvas_width + 20u) * 4u;
            const unsigned char *bezier = n->canvas_pixels + ((size_t)13 * n->canvas_width + 13u) * 4u;
            const unsigned char *clipped_line = n->canvas_pixels + ((size_t)22 * n->canvas_width + 16u) * 4u;
            if (triangle[2] != 255 || triangle[3] != 255) {
                printf("FAIL: path fill pixel was %u,%u,%u,%u\n", triangle[0], triangle[1], triangle[2], triangle[3]);
                return 1;
            }
            if (curve[0] != 255 || curve[1] != 255 || curve[2] != 0 || curve[3] != 255) {
                printf("FAIL: quadratic curve pixel was %u,%u,%u,%u\n", curve[0], curve[1], curve[2], curve[3]);
                return 1;
            }
            if (arc[0] != 0 || arc[1] != 255 || arc[2] != 255 || arc[3] != 255) {
                printf("FAIL: arc pixel was %u,%u,%u,%u\n", arc[0], arc[1], arc[2], arc[3]);
                return 1;
            }
            if (arc_center[3] != 0) {
                printf("FAIL: stroked arc filled its center (%u,%u,%u,%u)\n", arc_center[0], arc_center[1], arc_center[2], arc_center[3]);
                return 1;
            }
            if (bezier[0] != 255 || bezier[1] != 0 || bezier[2] != 255 || bezier[3] != 255) {
                printf("FAIL: Bezier curve pixel was %u,%u,%u,%u\n", bezier[0], bezier[1], bezier[2], bezier[3]);
                return 1;
            }
            if (clipped_line[0] != 255 || clipped_line[1] != 136 || clipped_line[2] != 0 || clipped_line[3] != 255) {
                printf("FAIL: clipped path pixel was %u,%u,%u,%u\n", clipped_line[0], clipped_line[1], clipped_line[2], clipped_line[3]);
                return 1;
            }
            {
                const unsigned char *ellipse_pixel = n->canvas_pixels + ((size_t)17 * n->canvas_width + 28u) * 4u;
                if (ellipse_pixel[0] != 255 || ellipse_pixel[1] != 255 ||
                    ellipse_pixel[2] != 255 || ellipse_pixel[3] != 255) {
                    printf("FAIL: ellipse outline pixel was %u,%u,%u,%u\n",
                           ellipse_pixel[0], ellipse_pixel[1], ellipse_pixel[2], ellipse_pixel[3]);
                    return 1;
                }
            }
            {
                const unsigned char *rect_pixel = n->canvas_pixels + ((size_t)3 * n->canvas_width + 27u) * 4u;
                if (rect_pixel[0] != 0 || rect_pixel[1] != 170 || rect_pixel[2] != 255 || rect_pixel[3] != 255) {
                    printf("FAIL: rect() path fill pixel was %u,%u,%u,%u\n", rect_pixel[0], rect_pixel[1], rect_pixel[2], rect_pixel[3]);
                    return 1;
                }
            }
            {
                const unsigned char *transformed_rect = n->canvas_pixels + ((size_t)21 * n->canvas_width + 4u) * 4u;
                if (transformed_rect[0] != 0xab || transformed_rect[1] != 0xcd ||
                    transformed_rect[2] != 0xef || transformed_rect[3] != 255) {
                    printf("FAIL: transformed fillRect pixel was %u,%u,%u,%u\n",
                           transformed_rect[0],transformed_rect[1],transformed_rect[2],transformed_rect[3]);
                    return 1;
                }
            }
            {
                const unsigned char *dash_on = n->canvas_pixels + ((size_t)20 * n->canvas_width + 10u) * 4u;
                const unsigned char *dash_off = n->canvas_pixels + ((size_t)20 * n->canvas_width + 13u) * 4u;
                if (dash_on[1] != 255 || dash_on[2] != 136 || dash_on[3] != 255 || dash_off[3] != 0) {
                    printf("FAIL: dashed stroke on/off pixels were %u,%u,%u,%u / %u,%u,%u,%u\n",
                           dash_on[0],dash_on[1],dash_on[2],dash_on[3],dash_off[0],dash_off[1],dash_off[2],dash_off[3]);
                    return 1;
                }
            }
            {
                const unsigned char *transformed = n->canvas_pixels + ((size_t)18 * n->canvas_width + 4u) * 4u;
                if (transformed[0] != 0xab || transformed[1] != 0xcd ||
                    transformed[2] != 0xef || transformed[3] != 255) {
                    printf("FAIL: transformed path pixel was %u,%u,%u,%u\n",
                           transformed[0], transformed[1], transformed[2], transformed[3]);
                    return 1;
                }
            }
            {
                const unsigned char *restored = n->canvas_pixels + ((size_t)11 * n->canvas_width + 27u) * 4u;
                if (restored[0] != 255 || restored[1] != 0 || restored[2] != 0 || restored[3] != 255) {
                    printf("FAIL: save()/restore() state was %u,%u,%u,%u\n", restored[0], restored[1], restored[2], restored[3]);
                    return 1;
                }
            }
        }
        {
            const unsigned char *transformed_clear = n->canvas_pixels +
                ((size_t)26 * n->canvas_width + 4u) * 4u;
            const unsigned char *clear_control = n->canvas_pixels +
                ((size_t)26 * n->canvas_width + 1u) * 4u;
            const unsigned char *transformed_stroke = n->canvas_pixels +
                ((size_t)32 * n->canvas_width + 3u) * 4u;
            const unsigned char *preserved_path = n->canvas_pixels +
                ((size_t)36 * n->canvas_width + 11u) * 4u;
            if (transformed_clear[3] != 0 ||
                clear_control[0] != 255 || clear_control[3] != 255) {
                printf("FAIL: transformed clearRect pixels were %u,%u,%u,%u / %u,%u,%u,%u\n",
                       transformed_clear[0], transformed_clear[1], transformed_clear[2], transformed_clear[3],
                       clear_control[0], clear_control[1], clear_control[2], clear_control[3]);
                return 1;
            }
            if (transformed_stroke[0] != 0 || transformed_stroke[1] != 255 ||
                transformed_stroke[2] != 0 || transformed_stroke[3] != 255) {
                printf("FAIL: transformed strokeRect pixel was %u,%u,%u,%u\n",
                       transformed_stroke[0], transformed_stroke[1],
                       transformed_stroke[2], transformed_stroke[3]);
                return 1;
            }
            if (preserved_path[0] != 255 || preserved_path[1] != 255 ||
                preserved_path[2] != 255 || preserved_path[3] != 255) {
                printf("FAIL: temporary rectangle methods changed the current path (%u,%u,%u,%u)\n",
                       preserved_path[0], preserved_path[1],
                       preserved_path[2], preserved_path[3]);
                return 1;
            }
        }
        {
            const unsigned char *butt_before = n->canvas_pixels + ((size_t)42 * n->canvas_width + 2u) * 4u;
            const unsigned char *butt_on = n->canvas_pixels + ((size_t)42 * n->canvas_width + 4u) * 4u;
            const unsigned char *square_before = n->canvas_pixels + ((size_t)48 * n->canvas_width + 2u) * 4u;
            const unsigned char *round_side = n->canvas_pixels + ((size_t)54 * n->canvas_width + 2u) * 4u;
            const unsigned char *round_corner = n->canvas_pixels + ((size_t)56 * n->canvas_width + 2u) * 4u;
            const unsigned char *miter_tip = n->canvas_pixels + ((size_t)40 * n->canvas_width + 24u) * 4u;
            const unsigned char *bevel_tip = n->canvas_pixels + ((size_t)48 * n->canvas_width + 16u) * 4u;
            const unsigned char *round_join = n->canvas_pixels + ((size_t)49 * n->canvas_width + 25u) * 4u;
            const unsigned char *round_join_corner = n->canvas_pixels + ((size_t)48 * n->canvas_width + 26u) * 4u;
            if (butt_before[3] != 0 || butt_on[3] != 255 ||
                square_before[3] != 255 || round_side[3] != 255 ||
                round_corner[3] != 0 || miter_tip[3] != 255 ||
                bevel_tip[3] != 0 || round_join[3] != 255 || round_join_corner[3] != 0) {
                printf("FAIL: cap/join pixels butt=%u on=%u square=%u round=%u corner=%u miter=%u bevel=%u roundJoin=%u roundCorner=%u\n",
                       butt_before[3],butt_on[3],square_before[3],round_side[3],round_corner[3],miter_tip[3],bevel_tip[3],round_join[3],round_join_corner[3]);
                return 1;
            }
        }
        {
            const unsigned char *clip_outside = n->canvas_pixels + ((size_t)60 * n->canvas_width + 1u) * 4u;
            const unsigned char *clip_cleared = n->canvas_pixels + ((size_t)60 * n->canvas_width + 3u) * 4u;
            const unsigned char *clip_nested = n->canvas_pixels + ((size_t)60 * n->canvas_width + 4u) * 4u;
            const unsigned char *clip_edge = n->canvas_pixels + ((size_t)60 * n->canvas_width + 6u) * 4u;
            const unsigned char *evenodd_fill = n->canvas_pixels + ((size_t)60 * n->canvas_width + 9u) * 4u;
            const unsigned char *evenodd_hole = n->canvas_pixels + ((size_t)60 * n->canvas_width + 11u) * 4u;
            const unsigned char *nonzero_outer = n->canvas_pixels + ((size_t)60 * n->canvas_width + 17u) * 4u;
            const unsigned char *nonzero_inner = n->canvas_pixels + ((size_t)60 * n->canvas_width + 19u) * 4u;
            if (clip_outside[0] != 255 || clip_outside[1] != 255 || clip_outside[2] != 0 ||
                clip_cleared[3] != 0 || clip_nested[2] != 255 || clip_nested[3] != 255 ||
                clip_edge[0] != 255 || clip_edge[1] != 255 || clip_edge[2] != 0 ||
                evenodd_fill[1] != 255 || evenodd_fill[3] != 255 || evenodd_hole[3] != 0 ||
                nonzero_outer[0] != 255 || nonzero_outer[3] != 255 ||
                nonzero_inner[0] != 255 || nonzero_inner[3] != 255) {
                printf("FAIL: clip mask pixels outside=%u,%u,%u,%u cleared=%u,%u,%u,%u nested=%u,%u,%u,%u edge=%u,%u,%u,%u evenodd=%u,%u,%u,%u hole=%u nonzero=%u,%u\n",
                       clip_outside[0],clip_outside[1],clip_outside[2],clip_outside[3],
                       clip_cleared[0],clip_cleared[1],clip_cleared[2],clip_cleared[3],
                       clip_nested[0],clip_nested[1],clip_nested[2],clip_nested[3],
                       clip_edge[0],clip_edge[1],clip_edge[2],clip_edge[3],
                       evenodd_fill[0],evenodd_fill[1],evenodd_fill[2],evenodd_fill[3],evenodd_hole[3],
                       nonzero_outer[0],nonzero_inner[0]);
                return 1;
            }
        }
        {
            const unsigned char *linear_left = n->canvas_pixels + ((size_t)66 * n->canvas_width + 1u) * 4u;
            const unsigned char *linear_right = n->canvas_pixels + ((size_t)66 * n->canvas_width + 30u) * 4u;
            const unsigned char *stroke_gradient_left = n->canvas_pixels + ((size_t)70 * n->canvas_width + 4u) * 4u;
            const unsigned char *stroke_gradient_right = n->canvas_pixels + ((size_t)70 * n->canvas_width + 28u) * 4u;
            const unsigned char *radial_center = n->canvas_pixels + ((size_t)76 * n->canvas_width + 20u) * 4u;
            const unsigned char *text_a = n->canvas_pixels + ((size_t)87 * n->canvas_width + 4u) * 4u;
            const unsigned char *image_three_arg = n->canvas_pixels + ((size_t)90 * n->canvas_width + 24u) * 4u;
            const unsigned char *image_five_arg = n->canvas_pixels + ((size_t)90 * n->canvas_width + 26u) * 4u;
            const unsigned char *image_nine_arg = n->canvas_pixels + ((size_t)90 * n->canvas_width + 28u) * 4u;
            const unsigned char *html_image_red = n->canvas_pixels + ((size_t)82 * n->canvas_width + 24u) * 4u;
            const unsigned char *html_image_green = n->canvas_pixels + ((size_t)82 * n->canvas_width + 27u) * 4u;
            if (linear_left[0] < 220 || linear_left[2] > 40 ||
                linear_right[2] < 220 || linear_right[0] > 40 ||
                stroke_gradient_left[0] < 150 || stroke_gradient_left[2] > 100 ||
                stroke_gradient_right[2] < 150 || stroke_gradient_right[0] > 100 ||
                radial_center[1] < 180 || radial_center[0] > 40 ||
                text_a[3] != 255 || text_a[0] != 255 || text_a[1] != 255 ||
                image_three_arg[0] != 0xaa || image_three_arg[1] != 0x55 || image_three_arg[3] != 255 ||
                image_five_arg[0] != 0xaa || image_five_arg[1] != 0x55 || image_five_arg[3] != 255 ||
                image_nine_arg[0] != 0xaa || image_nine_arg[1] != 0x55 || image_nine_arg[3] != 255 ||
                html_image_red[0] != 255 || html_image_red[1] != 0 || html_image_red[2] != 0 || html_image_red[3] != 255 ||
                html_image_green[0] != 0 || html_image_green[1] != 255 || html_image_green[2] != 0 || html_image_green[3] != 255) {
                printf("FAIL: gradient/text pixels linear=%u,%u,%u radial=%u,%u,%u text=%u,%u,%u,%u\n",
                       linear_left[0],linear_left[1],linear_left[2],
                       radial_center[0],radial_center[1],radial_center[2],
                       text_a[0],text_a[1],text_a[2],text_a[3]);
                return 1;
            }
        }
        {
            const unsigned char *dirty_put = n->canvas_pixels + ((size_t)106 * n->canvas_width + 3u) * 4u;
            const unsigned char *dirty_outside = n->canvas_pixels + ((size_t)106 * n->canvas_width + 2u) * 4u;
            const unsigned char *put_top_left = n->canvas_pixels + ((size_t)106 * n->canvas_width + 4u) * 4u;
            const unsigned char *put_top_right = n->canvas_pixels + ((size_t)106 * n->canvas_width + 5u) * 4u;
            const unsigned char *put_bottom_left = n->canvas_pixels + ((size_t)107 * n->canvas_width + 4u) * 4u;
            const unsigned char *put_bottom_right = n->canvas_pixels + ((size_t)107 * n->canvas_width + 5u) * 4u;
            if (dirty_put[0] != 210 || dirty_put[1] != 120 || dirty_put[2] != 30 || dirty_put[3] != 255 ||
                dirty_outside[3] != 0 ||
                put_top_left[0] != 12 || put_top_left[1] != 34 || put_top_left[2] != 56 || put_top_left[3] != 255 ||
                put_top_right[0] != 210 || put_top_right[1] != 120 || put_top_right[2] != 30 || put_top_right[3] != 255 ||
                put_bottom_left[0] != 70 || put_bottom_left[1] != 80 || put_bottom_left[2] != 90 || put_bottom_left[3] != 255 ||
                put_bottom_right[0] != 200 || put_bottom_right[1] != 210 || put_bottom_right[2] != 220 || put_bottom_right[3] != 255) {
                printf("FAIL: ImageData put pixels dirty=%u,%u,%u,%u outside=%u topLeft=%u,%u,%u,%u\n",
                       dirty_put[0],dirty_put[1],dirty_put[2],dirty_put[3],dirty_outside[3],
                       put_top_left[0],put_top_left[1],put_top_left[2],put_top_left[3]);
                return 1;
            }
        }
        {
            const char *ids[] = { "pattern-check-repeat", "pattern-check-x", "pattern-check-y", "pattern-check-none", "pattern-check-image", "pattern-stroke-check" };
            CwvNode *pattern_nodes[6] = { NULL, NULL, NULL, NULL, NULL, NULL };
            int node_index, mode;
            for (node_index = 0; node_index < r->node_count; node_index++) {
                for (mode = 0; mode < 6; mode++)
                    if (!strcmp(r->nodes[node_index].id, ids[mode]))
                        pattern_nodes[mode] = &r->nodes[node_index];
            }
            for (mode = 0; mode < 6; mode++) {
                if (!pattern_nodes[mode] || !pattern_nodes[mode]->canvas_pixels) {
                    printf("FAIL: CanvasPattern fixture %s was not initialized\n", ids[mode]);
                    return 1;
                }
            }
            {
                const unsigned char *repeat_red = pattern_nodes[0]->canvas_pixels;
                const unsigned char *repeat_green = pattern_nodes[0]->canvas_pixels + 4u;
                const unsigned char *repeat_blue = pattern_nodes[0]->canvas_pixels + 8u * 4u;
                const unsigned char *repeat_again = pattern_nodes[0]->canvas_pixels + 2u * 4u;
                const unsigned char *repeat_x_pixel = pattern_nodes[1]->canvas_pixels + 2u * 4u;
                const unsigned char *repeat_y_pixel = pattern_nodes[2]->canvas_pixels + ((size_t)2 * 2u) * 4u;
                const unsigned char *repeat_y_blue = pattern_nodes[2]->canvas_pixels + ((size_t)3 * 2u) * 4u;
                const unsigned char *none_blank = pattern_nodes[3]->canvas_pixels + 2u * 4u;
                const unsigned char *image_pattern_red = pattern_nodes[4]->canvas_pixels;
                const unsigned char *image_pattern_green = pattern_nodes[4]->canvas_pixels + 4u;
                const unsigned char *pattern_stroke_red = pattern_nodes[5]->canvas_pixels;
                const unsigned char *pattern_stroke_green = pattern_nodes[5]->canvas_pixels + 4u;
                if (repeat_red[0] != 255 || repeat_red[3] != 255 ||
                    repeat_green[1] != 255 || repeat_green[3] != 255 ||
                    repeat_blue[2] != 255 || repeat_blue[3] != 255 ||
                    repeat_again[0] != 255 || repeat_again[3] != 255 ||
                    repeat_x_pixel[0] != 255 || repeat_x_pixel[3] != 255 ||
                    repeat_y_pixel[0] != 255 || repeat_y_pixel[3] != 255 ||
                    repeat_y_blue[2] != 255 || repeat_y_blue[3] != 255 ||
                    none_blank[3] != 0 ||
                    image_pattern_red[0] != 255 || image_pattern_red[1] != 0 || image_pattern_red[3] != 255 ||
                    image_pattern_green[0] != 0 || image_pattern_green[1] != 255 || image_pattern_green[3] != 255 ||
                    pattern_stroke_red[0] != 255 || pattern_stroke_red[3] != 255 ||
                    pattern_stroke_green[1] != 255 || pattern_stroke_green[3] != 255) {
                    printf("FAIL: CanvasPattern repetition modes returned unexpected pixels (stroke=%u,%u,%u,%u / %u,%u,%u,%u)\n", pattern_stroke_red[0],pattern_stroke_red[1],pattern_stroke_red[2],pattern_stroke_red[3],pattern_stroke_green[0],pattern_stroke_green[1],pattern_stroke_green[2],pattern_stroke_green[3]);
                    return 1;
                }
            }
        }
        {
            const unsigned char *repeat_context_pixel = n->canvas_pixels + 4u * 4u;
            if (repeat_context_pixel[0] != 0x12 || repeat_context_pixel[1] != 0x34 ||
                repeat_context_pixel[2] != 0x56 || repeat_context_pixel[3] != 255) {
                printf("FAIL: repeated getContext did not preserve fillStyle (%u,%u,%u,%u)\n",
                       repeat_context_pixel[0], repeat_context_pixel[1],
                       repeat_context_pixel[2], repeat_context_pixel[3]);
                return 1;
            }
        }
        {
            const unsigned char *alpha_pixel = n->canvas_pixels + ((size_t)4 * n->canvas_width + 4u) * 4u;
            const unsigned char *clipped_pixel = n->canvas_pixels + ((size_t)10 * n->canvas_width + 15u) * 4u;
            if (alpha_pixel[0] < 136 || alpha_pixel[0] > 138 ||
                alpha_pixel[1] < 25 || alpha_pixel[1] > 27 ||
                alpha_pixel[2] < 42 || alpha_pixel[2] > 44 || alpha_pixel[3] != 255) {
                printf("FAIL: alpha composite pixel was %u,%u,%u,%u\n",
                       alpha_pixel[0], alpha_pixel[1], alpha_pixel[2], alpha_pixel[3]);
                return 1;
            }
            if (clipped_pixel[0] != 0x12 || clipped_pixel[1] != 0x34 ||
                clipped_pixel[2] != 0x56 || clipped_pixel[3] != 255) {
                printf("FAIL: clipped huge rectangle pixel was %u,%u,%u,%u\n",
                       clipped_pixel[0], clipped_pixel[1], clipped_pixel[2], clipped_pixel[3]);
                return 1;
            }
        }
    }
    /* ---- (86) Chrome/Firefox parity cases ---------------------------- */
    {
        static const char *ids[] = { "parity-nz", "parity-eo", "parity-state",
                                     "parity-pid", "parity-throw", "parity-clip9" };
        int idx[6], k;
        for (k = 0; k < 6; k++) {
            idx[k] = -1;
            for (i = 0; i < r->node_count; i++)
                if (!strcmp(r->nodes[i].id, ids[k])) { idx[k] = i; break; }
            if (idx[k] < 0 || !r->nodes[idx[k]].canvas_pixels) break;
        }
        /* The secondary fixture (webmanifest) has no parity surfaces. */
        if (k < 6) { printf("note: parity surfaces absent (id=%s)\n", ids[k]); goto parity_done; }
        {
            CwvNode *nz = &r->nodes[idx[0]], *eo = &r->nodes[idx[1]];
            const unsigned char *nz_px = nz->canvas_pixels + ((size_t)12 * nz->canvas_width + 12u) * 4u;
            const unsigned char *eo_px = eo->canvas_pixels + ((size_t)12 * eo->canvas_width + 12u) * 4u;
            /* nonzero: overlap of two same-direction rects is filled */
            if (nz_px[2] < 250 || nz_px[3] != 255) {
                printf("FAIL: default fill rule is not nonzero (%u,%u,%u,%u)\n",
                       nz_px[0], nz_px[1], nz_px[2], nz_px[3]);
                return 1;
            }
            /* evenodd: the same overlap is a hole */
            if (eo_px[2] > 4 || eo_px[3] != 0) {
                printf("FAIL: fill('evenodd') did not leave a hole (%u,%u,%u,%u)\n",
                       eo_px[0], eo_px[1], eo_px[2], eo_px[3]);
                return 1;
            }
        }
        {
            CwvNode *st = &r->nodes[idx[2]];
            const unsigned char *restored = st->canvas_pixels + ((size_t)1 * st->canvas_width + 1u) * 4u;
            const unsigned char *moved = st->canvas_pixels + ((size_t)1 * st->canvas_width + 21u) * 4u;
            if (restored[0] < 250 || restored[3] != 255) {
                printf("FAIL: restore() did not restore the transform (%u,%u,%u,%u)\n",
                       restored[0], restored[1], restored[2], restored[3]);
                return 1;
            }
            if (moved[3] != 0) { puts("FAIL: restored fill landed at the un-restored transform"); return 1; }
        }
        {
            CwvNode *pd = &r->nodes[idx[3]];
            const unsigned char *at_origin = pd->canvas_pixels + ((size_t)0 * pd->canvas_width + 0u) * 4u;
            const unsigned char *at_transform = pd->canvas_pixels + ((size_t)4 * pd->canvas_width + 20u) * 4u;
            if (at_origin[0] < 250 || at_origin[3] != 255) {
                printf("FAIL: putImageData did not ignore the transform (%u,%u,%u,%u)\n",
                       at_origin[0], at_origin[1], at_origin[2], at_origin[3]);
                return 1;
            }
            if (at_transform[3] != 0) { puts("FAIL: putImageData was position-shifted by the transform"); return 1; }
        }
        {
            CwvNode *th = &r->nodes[idx[4]];
            const unsigned char *px = th->canvas_pixels + ((size_t)1 * th->canvas_width + 1u) * 4u;
            if (!(px[1] > 200 && px[0] < 40)) {
                printf("FAIL: negative arc radius did not throw (%u,%u,%u,%u)\n",
                       px[0], px[1], px[2], px[3]);
                return 1;
            }
        }
        {
            CwvNode *c9 = &r->nodes[idx[5]];
            const unsigned char *px = c9->canvas_pixels + ((size_t)2 * c9->canvas_width + 2u) * 4u;
            if (px[3] == 0) { puts("FAIL: 9-arg drawImage with an off-image source rect drew nothing"); return 1; }
        }
    }
parity_done:;
    /* ---- (86) full API surface ------------------------------------- */
    {
        int api = -1, erase = -1, text = -1;
        for (i = 0; i < r->node_count; i++) {
            if (!strcmp(r->nodes[i].id, "api-check")) api = i;
            if (!strcmp(r->nodes[i].id, "api-erase")) erase = i;
            if (!strcmp(r->nodes[i].id, "api-text")) text = i;
        }
        if (api >= 0) {
            const unsigned char *px = r->nodes[api].canvas_pixels;
            if (!px) { puts("FAIL: api-check canvas has no backing store"); return 1; }
            if (!(px[1] > 200 && px[0] < 60)) {
                char console[4096];
                js_console_dump(r, console, sizeof(console));
                printf("FAIL: Canvas2D API surface check failed (pixel %u,%u,%u)\n%s\n",
                       px[0], px[1], px[2], console);
                return 1;
            }
            if (erase >= 0 && r->nodes[erase].canvas_pixels) {
                const unsigned char *ep = r->nodes[erase].canvas_pixels;
                if (ep[3] != 0) { printf("FAIL: destination-out did not erase (alpha %u)\n", ep[3]); return 1; }
                if (ep[4 * 4 + 4 + 3] == 0) { puts("FAIL: destination-out erased the untouched half"); return 1; }
            }
            if (text >= 0 && r->nodes[text].canvas_pixels) {
                const CwvNode *tn = &r->nodes[text];
                const unsigned char *blue = tn->canvas_pixels + 1u * 4u;
                int gx, gy, min_col = 999, max_col = -1;
                if (blue[2] < 200) { printf("FAIL: textBaseline=top did not paint at the top (%u,%u,%u)\n", blue[0], blue[1], blue[2]); return 1; }
                /* textAlign=right at x=64: the ink must end at the right edge */
                for (gy = 0; gy < tn->canvas_height; gy++)
                    for (gx = 0; gx < tn->canvas_width; gx++) {
                        const unsigned char *q = tn->canvas_pixels + ((size_t)gy * tn->canvas_width + (size_t)gx) * 4u;
                        if (q[1] > 200 && q[0] < 60) {
                            if (gx < min_col) min_col = gx;
                            if (gx > max_col) max_col = gx;
                        }
                    }
                if (max_col < 0) { puts("FAIL: textAlign=right drew nothing"); return 1; }
                if (max_col > 63 || max_col < 60) {
                    printf("FAIL: textAlign=right ink spans %d..%d, expected to end at 63\n", min_col, max_col);
                    return 1;
                }
            }
        }
    }
    puts("Canvas 2D test: PASS (paths, transforms, caps/joins, clipping, gradients, bitmap text, drawImage, patterns, ImageData, alpha, RGBA backing store)");
    ops->shutdown(&backend);
    return 0;
}
