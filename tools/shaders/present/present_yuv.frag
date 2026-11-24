#version 450
// Presents a packed planar YUV 4:2:0 (R8_UNORM, W x H*1.5) replay frame into the swapchain with rotation,
// aspect-fit/stretch, and smooth 2D camera zoom & pan (encoded in p.crop).
layout(set = 0, binding = 0) uniform sampler2D src;
layout(push_constant) uniform P {
    vec4 rot;    // mat2 columns (x, y) (z, w)
    vec4 off;    // xy: rot offset; z: overlay count; w: target aspect
    vec4 box;    // x0 y0 w h
    vec4 crop;   // u0 v0 du dv in upright [0..1] frame space (zoom + pan applied)
    vec4 extra;  // x = hist_w, y = hist_h, z = 0, w = 0
} p;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

void main() {
    vec2 up = mat2(p.rot.xy, p.rot.zw) * uv + p.off.xy;
    vec2 b = (up - p.box.xy) / p.box.zw;
    vec3 c = vec3(0.0);
    if (all(greaterThanEqual(b, vec2(0.0))) && all(lessThanEqual(b, vec2(1.0)))) {
        vec2 f = clamp(p.crop.xy + b * p.crop.zw, vec2(0.0), vec2(1.0));
        float W = p.extra.x;
        float H = p.extra.y;
        float Htot = H * 1.5;
        float invW = 1.0 / W;
        float invHtot = 1.0 / Htot;

        vec2 uvY = vec2(
            clamp(f.x, 0.5 * invW, 1.0 - 0.5 * invW),
            clamp(f.y * (2.0 / 3.0), 0.5 * invHtot, (H - 0.5) * invHtot)
        );
        float vChroma = clamp((H + f.y * (H * 0.5)) * invHtot, (H + 0.5) * invHtot, 1.0 - 0.5 * invHtot);
        vec2 uvU = vec2(clamp(f.x * 0.5, 0.5 * invW, 0.5 - 0.5 * invW), vChroma);
        vec2 uvV = vec2(clamp(0.5 + f.x * 0.5, 0.5 + 0.5 * invW, 1.0 - 0.5 * invW), vChroma);

        float y = texture(src, uvY).r;
        float cb = texture(src, uvU).r - 0.5;
        float cr = texture(src, uvV).r - 0.5;
        c = clamp(vec3(
            y + 1.5748 * cr,
            y - 0.187324 * cb - 0.468124 * cr,
            y + 1.8556 * cb
        ), 0.0, 1.0);
    }
    color = vec4(c, 1.0);
}
