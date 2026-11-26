#version 450
// Instanced quad for each touch control circle / FPS counter digit pair.
// Covers only the circle's bounding box (radius + 0.006), avoiding fullscreen overlay loops and font table spills.
struct Shape {
    vec4 geom;    // x, y (upright uv), radius (in target heights), alpha
    uvec4 glyphs; // x: g1 rows 0..5 (5 bits/row), y: g2 rows 0..5, z: g1_r6 | (g2_r6<<5) | (has_g1<<10) | (has_g2<<11), w: 0
};
layout(set = 0, binding = 1) uniform Overlay {
    Shape shapes[32];
} ov;
layout(push_constant) uniform P {
    vec4 rot;   // mat2 columns (x, y) (z, w) mapping host uv -> upright uv
    vec4 off;   // xy: rot offset; z: count; w: aspect (upright width / height)
    vec4 box;
    vec4 crop;
} p;

layout(location = 0) out vec2 v_local;
layout(location = 1) flat out vec4 v_geom;
layout(location = 2) flat out uvec4 v_glyphs;

void main() {
    const vec2 kQuad[6] = vec2[](
        vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0),
        vec2( 1.0, -1.0), vec2(1.0,  1.0), vec2(-1.0, 1.0)
    );
    Shape sh = ov.shapes[gl_InstanceIndex];
    float r = sh.geom.z;
    float r_out = r + 0.005;
    float pad_r = r + 0.006;
    vec2 v = kQuad[gl_VertexIndex] * pad_r;
    vec2 up = vec2(sh.geom.x + v.x / p.off.w, sh.geom.y + v.y);
    // Inverse of up = M * uv + off.xy (M is an orthogonal 2D rotation matrix -> M^-1 = transpose(M))
    vec2 uv = transpose(mat2(p.rot.xy, p.rot.zw)) * (up - p.off.xy);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
    v_local = v;
    v_geom = vec4(r * r, r_out * r_out, 10.0 / max(r, 1e-4), sh.geom.w);
    v_glyphs = sh.glyphs;
}
