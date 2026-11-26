#version 450
// Draws the picture as a 2-triangle quad covering only `p.box` in upright space, transformed to host NDC.
// Eliminates shading the black letterbox bars (cleared via LOAD_OP_CLEAR) and moves mat2/box/crop out of present.frag.
layout(push_constant) uniform P {
    vec4 rot;   // mat2 columns (x, y) (z, w) mapping host uv -> upright uv
    vec4 off;   // xy: rot offset; z: count; w: aspect
    vec4 box;   // x0 y0 w h
    vec4 crop;  // u0 v0 du dv
} p;
layout(location = 0) out vec2 uv;

void main() {
    const vec2 kQuad[6] = vec2[](
        vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0),
        vec2(1.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 1.0)
    );
    vec2 q = kQuad[gl_VertexIndex];
    vec2 up = p.box.xy + q * p.box.zw;
    vec2 host_uv = transpose(mat2(p.rot.xy, p.rot.zw)) * (up - p.off.xy);
    gl_Position = vec4(host_uv * 2.0 - 1.0, 0.0, 1.0);
    uv = p.crop.xy + q * p.crop.zw;
}
