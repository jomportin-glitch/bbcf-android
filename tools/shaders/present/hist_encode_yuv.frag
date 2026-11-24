#version 450
// Single-pass RGB -> packed planar YUV 4:2:0 (BT.709 full-range) encoder into R8_UNORM (W x H*1.5).
// Cuts frame-history VRAM & write bandwidth by 2.67x vs RGBA8 while keeping 100% full-resolution luma sharpness,
// allowing native 1080p/720p Instant Replay buffers up to 10-20s on mobile GPUs.
layout(set = 0, binding = 0) uniform sampler2D src;
layout(push_constant) uniform P {
    vec4 rot;
    vec4 off;
    vec4 box;
    vec4 crop;   // u0, v0, du, dv: upright [0..1] -> src texture UV (handles lower-left origin flip)
    vec4 extra;  // x = hist_w, y = hist_h, z = 0, w = 0
} p;
layout(location = 0) out float out_val;

void main() {
    float W = p.extra.x;
    float H = p.extra.y;
    vec2 fc = gl_FragCoord.xy;
    if (fc.y < H) {
        vec2 uv = fc / vec2(W, H);
        vec3 rgb = texture(src, p.crop.xy + uv * p.crop.zw).rgb;
        out_val = clamp(dot(rgb, vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
    } else {
        float halfW = W * 0.5;
        float halfH = H * 0.5;
        bool isV = fc.x >= halfW;
        float cx = isV ? (fc.x - halfW) : fc.x;
        float cy = fc.y - H;
        vec2 uv = vec2(cx / halfW, cy / halfH);
        vec3 rgb = texture(src, p.crop.xy + uv * p.crop.zw).rgb;
        float y = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
        if (!isV) {
            out_val = clamp((rgb.b - y) * 0.5389092 + 0.5, 0.0, 1.0);
        } else {
            out_val = clamp((rgb.r - y) * 0.6350013 + 0.5, 0.0, 1.0);
        }
    }
}
