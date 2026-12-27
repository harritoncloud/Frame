// Turns the desktop image into the NV12 picture the encoder takes: BT.709, limited range.
cbuffer Settings : register(b0) {
    float4 area;        // where the image lies in the output: x, y, width, height
    float2 source;      // size of the desktop texture
    float2 ratio;       // source texels per output pixel, at least 1, along the texture axes
    float4 turn;        // 2x2 matrix from the picture the user sees to the texture
    float2 canvas;      // size of the output
    float white;        // HDR only: brightness of ordinary white, 1 = 80 nits
    float unused;
};
Texture2D<float4> image : register(t0);
SamplerState smooth : register(s0);

float4 vsScreen(uint id : SV_VertexID) : SV_Position {
    float2 p = float2(id << 1 & 2, id & 2);
    return float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1);
}

// HDR desktops arrive as linear light. Ordinary white maps to white, brighter parts roll off.
float3 toSdr(float3 c) {
    c = max(c / white, 0);
    float peak = max(c.r, max(c.g, c.b));
    const float knee = 0.8;
    if (peak > knee) c *= (knee + (1 - knee) * (1 - exp((knee - peak) / (1 - knee)))) / peak;
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(max(c, 1e-6), 1 / 2.4) - 0.055;
}

float3 texel(int2 at) {
    float3 c = image.Load(int3(clamp(at, 0, int2(source) - 1), 0)).rgb;
#ifdef HDR
    c = toSdr(c);
#endif
    return c;
}

float4 psCopy(float4 pos : SV_Position) : SV_Target { return float4(texel(int2(pos.xy)), 1); }

float weight(float x) {
    x = abs(x);
    return x < 1 ? (1.5 * x - 2.5) * x * x + 1 : x < 2 ? ((-0.5 * x + 2.5) * x - 4) * x + 2 : 0;
}

float4 psScale(float4 pos : SV_Position) : SV_Target {
    float2 p = (pos.xy - area.xy) / area.zw;
    if (any(p < 0) || any(p > 1)) return float4(0, 0, 0, 1);
    p -= 0.5;
    float2 at = (float2(dot(turn.xy, p), dot(turn.zw, p)) + 0.5) * source - 0.5;
    int2 first = int2(ceil(at - 2 * ratio)), last = int2(floor(at + 2 * ratio));
    float3 sum = 0;
    float total = 0;
    [loop] for (int y = first.y; y <= last.y; y++) {
        float wy = weight((y - at.y) / ratio.y);
        [loop] for (int x = first.x; x <= last.x; x++) {
            float w = wy * weight((x - at.x) / ratio.x);
            sum += w * texel(int2(x, y));
            total += w;
        }
    }
    return float4(saturate(sum / total), 1);
}

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

float psLuma(float4 pos : SV_Position) : SV_Target {
    float3 c = saturate(image.Load(int3(pos.xy, 0)).rgb);
    return (16 + 219 * dot(c, kLuma)) / 255;
}

float2 psChroma(float4 pos : SV_Position) : SV_Target {
    // Chroma sits on the even luma column, halfway between two rows.
    float2 corner = floor(pos.xy) * 2 + float2(0, 1);
    float3 c = saturate((image.SampleLevel(smooth, corner / canvas, 0).rgb + image.SampleLevel(smooth, (corner + float2(1, 0)) / canvas, 0).rgb) * 0.5);
    float y = dot(c, kLuma);
    return (128 + 224 * float2((c.b - y) / 1.8556, (c.r - y) / 1.5748)) / 255;
}

// The way back, for clips that are played: what luma, both chromas and 1 contribute to each colour.
cbuffer Colours : register(b1) {
    float4 red, green, blue;
    float2 first;       // where the picture begins in the textures
    float2 whole;       // size of the textures
    float2 last;        // the middle of the last chroma sample that belongs to the picture
    float2 unused2;
};
Texture2DArray<float> luma : register(t1);
Texture2DArray<float2> chroma : register(t2);

float4 psPicture(float4 pos : SV_Position) : SV_Target {
    float2 at = pos.xy + first;
    float4 c = float4(luma.Load(int4(at, 0, 0)), chroma.SampleLevel(smooth, float3(clamp(at + float2(0.5, 0), first + 1, last) / whole, 0), 0), 1);
    return float4(dot(c, red), dot(c, green), dot(c, blue), 1);
}

struct Pointer { float4 pos : SV_Position; float2 uv : TEXCOORD; };

// `area` holds the pointer rectangle in output pixels here.
Pointer vsPointer(uint id : SV_VertexID) {
    Pointer o;
    o.uv = float2(id & 1, id >> 1);
    float2 p = (area.xy + o.uv * area.zw) / canvas;
    o.pos = float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1);
    return o;
}

float4 psPointer(Pointer i) : SV_Target { return image.SampleLevel(smooth, i.uv, 0); }
