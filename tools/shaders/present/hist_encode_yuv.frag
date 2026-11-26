#version 450
precision mediump float;
// Single-pass RGB -> packed planar YUV 4:2:0 (BT.709 full-range) encoder into R8_UNORM (W x H*1.5).
// Cuts frame-history VRAM & write bandwidth by 2.67x vs RGBA8 while keeping 100% full-resolution luma sharpness,
// allowing native 1080p/720p Instant Replay buffers up to 10-20s on mobile GPUs.
layout(set = 0, binding = 0) uniform mediump sampler2D src;
layout(push_constant) uniform P {
    highp vec4 rot;
    highp vec4 off;
    highp vec4 box;
    highp vec4 crop;   // u0, v0, du, dv: upright [0..1] -> src texture UV (handles lower-left origin flip)
    highp vec4 extra;  // x = hist_w, y = hist_h, z = 0, w = 0
} p;
layout(location = 0) out mediump float out_val;

void main() {
    highp float W = p.extra.x;
    highp float H = p.extra.y;
    highp vec2 fc = gl_FragCoord.xy;
    if (fc.y < H) {
        highp vec2 uv = fc / vec2(W, H);
        mediump vec3 rgb = texture(src, p.crop.xy + uv * p.crop.zw).rgb;
        out_val = clamp(dot(rgb, vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
    } else {
        highp float halfW = W * 0.5;
        highp float halfH = H * 0.5;
        bool isV = fc.x >= halfW;
        highp float cx = isV ? (fc.x - halfW) : fc.x;
        highp float cy = fc.y - H;
        highp vec2 uv = vec2(cx / halfW, cy / halfH);
        mediump vec3 rgb = texture(src, p.crop.xy + uv * p.crop.zw).rgb;
        mediump float y = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
        if (!isV) {
            out_val = clamp((rgb.b - y) * 0.5389092 + 0.5, 0.0, 1.0);
        } else {
            out_val = clamp((rgb.r - y) * 0.6350013 + 0.5, 0.0, 1.0);
        }
    }
}
