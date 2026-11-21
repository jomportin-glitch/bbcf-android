#version 450
// Draws one touch control circle + optional 1- or 2-glyph 5x7 label with premultiplied alpha output.
layout(location = 0) in vec2 v_local;
layout(location = 1) flat in vec4 v_geom;
layout(location = 2) flat in uvec4 v_glyphs;
layout(location = 0) out vec4 color;

float glyph_bit(uint lo30, uint hi5, vec2 q) {
    if (q.x < 0.0 || q.y < 0.0 || q.x >= 5.0 || q.y >= 7.0) return 0.0;
    uint ry = uint(q.y);
    uint row = (ry < 6u) ? ((lo30 >> (ry * 5u)) & 31u) : hi5;
    return float((row >> (4u - uint(q.x))) & 1u);
}

float label_bit(vec2 q) {
    float m = glyph_bit(v_glyphs.x, v_glyphs.z & 31u, q);
    if ((v_glyphs.z & 2048u) != 0u)
        m = max(m, glyph_bit(v_glyphs.y, (v_glyphs.z >> 5u) & 31u, q - vec2(6.0, 0.0)));
    return m;
}

void main() {
    float r = v_geom.z;
    float a = v_geom.w;
    float d = length(v_local);
    if (d < r) {
        vec3 premul = vec3(a);
        float out_a = a;
        if ((v_glyphs.z & 1024u) != 0u) {
            bool has_g2 = (v_glyphs.z & 2048u) != 0u;
            vec2 q = v_local / (r * 0.1) + vec2(has_g2 ? 5.5 : 2.5, 3.5);
            float k = a > 0.0 ? min(1.0, a * 3.5) : 1.0;
            float sa = 0.6 * k * label_bit(q - vec2(0.35));
            premul *= (1.0 - sa);
            out_a = out_a + sa * (1.0 - out_a);
            float ta = k * label_bit(q);
            premul = premul * (1.0 - ta) + vec3(ta);
            out_a = out_a + ta * (1.0 - out_a);
        }
        color = vec4(premul, out_a);
    } else if (d < r + 0.005) {
        float ba = min(1.0, a * 3.0);
        if (ba <= 0.0) discard;
        color = vec4(vec3(ba), ba);
    } else {
        discard;
    }
}
