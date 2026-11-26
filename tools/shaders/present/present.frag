#version 450
precision mediump float;
// Samples the upright game picture at pre-transformed `uv` from present_quad.vert. Alpha is 1.
// Letterbox bars are cleared via LOAD_OP_CLEAR; touch controls are drawn separately (overlay.vert/frag).
layout(set = 0, binding = 0) uniform mediump sampler2D src;
layout(location = 0) in highp vec2 uv;
layout(location = 0) out mediump vec4 color;

void main() {
    color = vec4(texture(src, uv).rgb, 1.0);
}
