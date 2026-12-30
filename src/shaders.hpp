#pragma once

// Everything here works in monitor pixels, y down.

inline constexpr int MAX_PANES   = 16;
inline constexpr int MAX_BRIDGES = 32;
inline constexpr int MAX_BARS    = 4;

inline const char* const LIQUID_VERT = R"#(#version 300 es
uniform mat3 proj;
in vec2 pos;
in vec2 texcoord;
out vec2 v_uv;
void main() {
    gl_Position = vec4(proj * vec3(pos, 1.0), 1.0);
    v_uv = texcoord;
}
)#";

// The glass: a union of padded panes, joined by bridges through a smooth
// minimum. A bridge has its own blend radius, so a stretched neck is gooey and
// a settled seam is nearly flat.
inline const char* const LIQUID_FRAG = R"#(#version 300 es
precision highp float;
in vec2 v_uv;
out vec4 fragColor;

uniform vec2  uOrigin;
uniform vec2  uSize;
uniform vec2  uMonitor;
uniform float uScale;
uniform float uAlpha;
uniform float uFocus;
uniform float uOpacity;
uniform vec3  uTint;
uniform float uHasGlass;
uniform sampler2D uGlass;

uniform int  uPaneN;
uniform vec4 uPane[16];   // center, half size (without padding)
uniform vec2 uPaneP[16];  // corner radius, padding
uniform int  uBridgeN;
uniform vec4 uBridge[32]; // center, half size
uniform vec2 uBridgeP[32];// corner radius, blend radius
uniform vec4 uPull;       // the box the goo of a drag runs through, or no size
uniform vec4 uHandle;     // center, half size
uniform float uHandleA;
uniform vec4  uMark;      // the pane with the focus: center, half size
uniform vec4  uDrop;      // the edge a drop would go to: center, half size
uniform float uDropA;
uniform vec2  uMarkP;     // corner radius, opacity
uniform int   uBarN;
uniform vec4  uBar[4];      // center, half size
uniform float uBarHover[4]; // button under the pointer, or -1
uniform vec4  uBarColor;
uniform vec3  uInk;
uniform vec2  uBarDots[4];  // how many windows, which has the focus

float box(vec2 p, vec2 b, float r) {
    r = min(r, min(b.x, b.y));
    vec2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float smin(float a, float b, float k) {
    float h = max(k - abs(a - b), 0.0) / k;
    return min(a, b) - h * h * k * 0.25;
}

float field(vec2 p) {
    // Panes only melt into each other around the goo of a drag. Without it the
    // two curves of a neck would meet in a crease.
    float melt = 0.01;
    if (uPull.z > 0.0)
        melt += 40.0 * uScale * (1.0 - smoothstep(0.0, 36.0 * uScale, box(p - uPull.xy, uPull.zw, 0.0)));

    float d = 1e5;
    for (int i = 0; i < uPaneN; i++)
        d = smin(d, box(p - uPane[i].xy, uPane[i].zw + uPaneP[i].y, uPaneP[i].x + uPaneP[i].y), melt);
    for (int i = 0; i < uBridgeN; i++)
        d = smin(d, box(p - uBridge[i].xy, uBridge[i].zw, uBridgeP[i].x), max(uBridgeP[i].y, 0.01));
    return d;
}

float segment(vec2 p, vec2 a, vec2 b) {
    vec2 v = b - a;
    return length(p - a - v * clamp(dot(p - a, v) / dot(v, v), 0.0, 1.0));
}

// Close, maximize and minimize, one stroke wide.
float button(vec2 p, int i) {
    if (i == 0)
        return min(segment(p, vec2(-3.8), vec2(3.8)), segment(p, vec2(-3.8, 3.8), vec2(3.8, -3.8)));
    if (i == 1)
        return abs(box(p, vec2(4.2), 1.8));
    return segment(p, vec2(-4.2, 0.0), vec2(4.2, 0.0));
}

void main() {
    vec2 p = uOrigin + v_uv * uSize;

    // The panes themselves stay clear, so a see-through window is not tinted.
    float inner = 1e5;
    for (int i = 0; i < uPaneN; i++)
        inner = min(inner, box(p - uPane[i].xy, uPane[i].zw, uPaneP[i].x));
    if (inner < -2.0 * uScale)
        discard;

    float s = uScale;
    float d = field(p);
    float cover = clamp(0.5 - d, 0.0, 1.0);

    float shadow = 0.0;
    if (cover < 1.0) {
        float sd = field(p - vec2(0.0, 7.0 * s));
        shadow = 0.30 * exp(-max(sd, 0.0) / (13.0 * s)) * (1.0 - smoothstep(30.0 * s, 44.0 * s, sd));
    }

    vec3 col = vec3(0.0);
    if (cover > 0.0) {
        vec2 e = vec2(1.0, 0.0);
        vec2 n = vec2(field(p + e.xy) - field(p - e.xy), field(p + e.yx) - field(p - e.yx));
        n /= max(length(n), 1e-4);

        // Bend the backdrop towards the rim, the way a thick edge of glass does.
        float edge = clamp(1.0 + d / (9.0 * s), 0.0, 1.0);
        vec2  uv   = (p - n * edge * edge * 34.0 * s) / uMonitor;
        vec3  g    = mix(uTint * 0.55 + 0.12, texture(uGlass, clamp(uv, 0.0, 1.0)).rgb, uHasGlass);

        float l = dot(g, vec3(0.299, 0.587, 0.114));
        g = mix(vec3(l), g, 1.25);
        g = g * 1.06 + 0.10 + 0.08 * uFocus;
        g = mix(g, uTint, 0.07 + 0.13 * uFocus);

        // The top of a group is tinted as titlebars are, and runs out into the
        // glass instead of ending in an edge.
        for (int i = 0; i < uBarN; i++) {
            vec2  q = p - uBar[i].xy;
            float x = 1.0 - smoothstep(uBar[i].z + 8.0 * s, uBar[i].z + 12.0 * s, abs(q.x));
            float y = 1.0 - smoothstep(uBar[i].w - 2.0 * s, uBar[i].w + 22.0 * s, q.y);
            float t = clamp(q.y / uBar[i].w * 0.5 + 0.5, 0.0, 1.0);
            g = mix(g, uBarColor.rgb, x * y * uBarColor.a * mix(0.62, 0.86, t));
        }

        // Lit from the top left, with a fainter bounce opposite.
        float light = dot(n, normalize(vec2(-0.55, -0.84)));
        float rim   = smoothstep(-2.2 * s, -0.4 * s, d);
        float spec  = 0.20 + 0.60 * pow(max(light, 0.0), 1.5) + 0.26 * pow(max(-light, 0.0), 2.0);
        g += rim * spec * (0.55 + 0.45 * uFocus);

        // A soft contact line where the window sits in the glass.
        g *= 1.0 - 0.22 * (1.0 - smoothstep(0.0, 2.5 * s, inner));
        for (int i = 0; i < uBarN; i++) {
            vec2  q   = p - uBar[i].xy;
            vec2  h   = uBar[i].zw;
            float ink = 0.55 + 0.35 * uFocus;
            if (abs(q.x) > h.x || abs(q.y) > h.y)
                continue;

            // A dot for each window. The one with the focus is drawn out.
            float x = -h.x + 16.0 * s;
            for (int b = 0; b < int(uBarDots[i].x); b++) {
                float on   = clamp(1.0 - abs(float(b) - uBarDots[i].y), 0.0, 1.0);
                float half_ = (2.5 + 5.0 * on) * s;
                float m    = box(q - vec2(x + half_, 0.0), vec2(half_, 2.5 * s), 99.0);
                g = mix(g, mix(uInk, uTint, on), clamp(0.5 - m, 0.0, 1.0) * mix(0.35, 0.6 + 0.4 * uFocus, on));
                x += 2.0 * half_ + 5.0 * s;
            }

            for (int b = 0; b < 3; b++) {
                vec2 c = (q - vec2(h.x, 0.0)) / s + vec2(28.0 + 28.0 * float(b), 0.0);
                if (abs(c.x) > 14.0)
                    continue;
                bool hot = abs(uBarHover[i] - float(b)) < 0.5;
                vec3 pen = uInk;
                if (hot) {
                    float m = clamp((0.5 - (length(c) - 10.5)) * s, 0.0, 1.0);
                    g   = mix(g, b == 0 ? vec3(0.86, 0.27, 0.27) : uInk, m * (b == 0 ? 0.95 : 0.18));
                    pen = b == 0 ? vec3(1.0) : uInk;
                }
                g = mix(g, pen, (hot ? 1.0 : ink) * clamp((1.1 - button(c, b)) * s, 0.0, 1.0));
            }
        }
        // A line around the window that has the focus.
        if (uMarkP.y > 0.0) {
            float m = abs(box(p - uMark.xy, uMark.zw, uMarkP.x) - 1.4 * s) - 1.2 * s;
            g = mix(g, uTint, clamp(0.5 - m, 0.0, 1.0) * uMarkP.y);
        }
        if (uDropA > 0.0) {
            float m = box(p - uDrop.xy, uDrop.zw, 99.0);
            g = mix(g, uTint, 0.55 * exp(-max(m, 0.0) / (5.0 * s)) * uDropA);
            g = mix(g, mix(uTint, vec3(1.0), 0.35), clamp(0.5 - m, 0.0, 1.0) * uDropA);
        }
        col = clamp(g, 0.0, 1.0);
    }

    float a = cover * uOpacity;

    if (uHandleA > 0.0) {
        float h = clamp(0.5 - box(p - uHandle.xy, uHandle.zw, 99.0), 0.0, 1.0) * uHandleA;
        col = mix(col, vec3(1.0), h);
        a   = max(a, h);
    }

    shadow *= (1.0 - a);
    fragColor = vec4(col * a, a + shadow) * uAlpha;
}
)#";

inline const char* const COPY_VERT = R"#(#version 300 es
in vec2 pos;
in vec2 texcoord;
out vec2 v_uv;
void main() {
    gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);
    v_uv = texcoord;
}
)#";

// Wallpaper to a tiny texture. The taps cover the whole footprint of an output
// pixel, or a detailed wallpaper would shimmer.
inline const char* const DOWN_FRAG = R"#(precision highp float;
in vec2 v_uv;
out vec4 fragColor;
uniform SAMPLER uTex;
uniform vec2 uPixel;
void main() {
    vec3 c = vec3(0.0);
    for (int y = 0; y < 6; y++)
        for (int x = 0; x < 6; x++)
            c += texture(uTex, v_uv + (vec2(float(x), float(y)) - 2.5) / 6.0 * uPixel).rgb;
    fragColor = vec4(c / 36.0, 1.0);
}
)#";

inline const char* const BLUR_FRAG = R"#(#version 300 es
precision highp float;
in vec2 v_uv;
out vec4 fragColor;
uniform sampler2D uTex;
uniform vec2 uStep;
void main() {
    vec3  c = vec3(0.0);
    float w = 0.0;
    for (int i = -6; i <= 6; i++) {
        float g = exp(-float(i * i) / 14.0);
        c += texture(uTex, clamp(v_uv + uStep * float(i), 0.0, 1.0)).rgb * g;
        w += g;
    }
    fragColor = vec4(c / w, 1.0);
}
)#";
