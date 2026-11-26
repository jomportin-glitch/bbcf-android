#version 450
precision mediump float;
precision highp int;
// Draws one touch control circle + optional 1- or 2-glyph 5x7 label with premultiplied alpha output.
layout(location = 0) in highp vec2 v_local;
layout(location = 1) flat in highp vec4 v_geom; // x=r^2, y=(r+0.005)^2, z=10/r, w=alpha
layout(location = 2) flat in uvec4 v_glyphs;
layout(location = 0) out mediump vec4 color;

mediump float glyph_bit(uint lo30, uint hi5, mediump vec2 q) {
    if (q.x < 0.0 || q.y < 0.0 || q.x >= 5.0 || q.y >= 7.0) return 0.0;
    uint ry = uint(q.y);
    uint row = (ry < 6u) ? ((lo30 >> (ry * 5u)) & 31u) : hi5;
    return float((row >> (4u - uint(q.x))) & 1u);
}

mediump float label_bit(mediump vec2 q, bool has_g2) {
    mediump float m = glyph_bit(v_glyphs.x, v_glyphs.z & 31u, q);
    if (has_g2)
        m = max(m, glyph_bit(v_glyphs.y, (v_glyphs.z >> 5u) & 31u, q - vec2(6.0, 0.0)));
    return m;
}

void main() {
    highp float d2 = dot(v_local, v_local);
    if (d2 >= v_geom.y) discard;
    mediump float a = v_geom.w;
    if (d2 < v_geom.x) {
        mediump vec3 premul = vec3(a);
        mediump float out_a = a;
        if ((v_glyphs.z & 1024u) != 0u) {
            bool has_g2 = (v_glyphs.z & 2048u) != 0u;
            mediump vec2 q = vec2(v_local * v_geom.z) + vec2(has_g2 ? 5.5 : 2.5, 3.5);
            mediump float max_x = has_g2 ? 11.35 : 5.35;
            if (q.x >= 0.0 && q.y >= 0.0 && q.x < max_x && q.y < 7.35) {
                mediump float k = a > 0.0 ? min(1.0, a * 3.5) : 1.0;
                mediump float sa = 0.6 * k * label_bit(q - vec2(0.35), has_g2);
                premul *= (1.0 - sa);
                out_a = out_a + sa * (1.0 - out_a);
                mediump float ta = k * label_bit(q, has_g2);
                premul = premul * (1.0 - ta) + vec3(ta);
                out_a = out_a + ta * (1.0 - out_a);
            } else if (a <= 0.0) {
                discard;
            }
        }
        color = vec4(premul, out_a);
    } else {
        mediump float ba = min(1.0, a * 3.0);
        if (ba <= 0.0) discard;
        color = vec4(vec3(ba), ba);
    }
}
