// Makes a film ready for a site that compresses hard, and enlarges it. What the steps are good for stands in film.cpp.
cbuffer Settings : register(b0) {
    float2 size;        // of the picture that is read
    float2 made;        // of what becomes of it, in the last steps
    int2 way;           // from one point to the next while something is spread
    int band;           // which of the three
    int moved;          // whether the stored colour has to be put back in place
    float4 gains[21];   // for each band seven strengths: x for the brightness, y for the colour
    float4 back[25];    // x: what puts the stored colour back in place
};
Texture2D<float4> a : register(t0), b : register(t1), c : register(t2), d : register(t3);
SamplerState smooth : register(s0);

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

float4 point_(Texture2D<float4> t, float2 pos) { return t.Load(int3(pos, 0)); }
float4 within(Texture2D<float4> t, int2 at, int2 last) { return t.Load(int3(clamp(at, 0, last), 0)); }

// Colour is stored at half the size, on the even columns and halfway between two rows. This is what a player sees between.
float4 spread(Texture2D<float4> t, float2 pos) { return t.SampleLevel(smooth, (pos + float2(0.5, 0)) / size, 0); }

// The way back: the mean of the points around a stored colour.
float4 gathered(Texture2D<float4> t, int2 at) {
    const int2 m = at * 2;
    const int left = max(m.x - 1, 0);
    float4 sum = 0;
    [unroll] for (int j = 0; j < 2; j++) sum += t.Load(int3(left, m.y + j, 0)) + 2 * t.Load(int3(m.x, m.y + j, 0)) + t.Load(int3(m.x + 1, m.y + j, 0));
    return sum / 8;
}

// What a colour adds to the brightness of red, green and blue.
float3 shift(float2 tint) { return float3(1.5748 * tint.y, -0.187324 * tint.x - 0.468124 * tint.y, 1.8556 * tint.x); }

float lightOf(float y, float2 tint) {
    const float3 seen = saturate(y + shift(tint));
    return dot(seen * seen, kLuma);
}

float brightnessFor(float light, float3 by) {
    float y = sqrt(max(light - dot(by * by, kLuma), 0));
    [branch] if (any(y + by < -0.001) || any(y + by > 1.001))
        [unroll] for (int i = 0; i < 2; i++) {
            const float3 seen = saturate(y + by);
            y = clamp(y + (light - dot(seen * seen, kLuma)) / max(2 * dot(seen < 1 ? seen : 0, kLuma), 0.05), -15 / 219.0, 1 + 19 / 219.0);
        }
    return y;
}

struct Two { float4 first : SV_Target0, second : SV_Target1; };

// ---------------------------------------------------------------- colour

float2 stored(int2 at) { return (float2(a.Load(int3(at, 0)).r, b.Load(int3(at, 0)).r) * 255 - 128) / 224; }

float2 psStored(float4 pos : SV_Position) : SV_Target {
    const int2 at = int2(pos.xy), last = (int2(size) >> 1) - 1;
    [branch] if (!moved) return stored(at);
    float2 sum = 0;
    [unroll] for (int j = -2; j <= 2; j++) [unroll] for (int i = -2; i <= 2; i++) sum += back[j * 5 + i + 12].x * stored(clamp(at + int2(i, j), 0, last));
    return sum;
}

float4 psBegin(float4 pos : SV_Position) : SV_Target {
    const float y = (point_(a, pos.xy).r * 255 - 16) / 219;
    const float2 tint = spread(b, pos.xy).xy;
    return float4(y, tint, lightOf(y, tint));
}

float4 psLow(float4 pos : SV_Position) : SV_Target { return float4(gathered(a, int2(pos.xy)).x, point_(b, pos.xy).xy, 0); }

static const float kAround[4] = {0.3125, 0.2344, 0.0938, 0.0156};

Two psMoments(float4 pos : SV_Position) {
    Two o = (Two)0;
    [unroll] for (int i = -3; i <= 3; i++) {
        const float3 v = within(a, int2(pos.xy) + int2(i, 0), (int2(size) >> 1) - 1).xyz;
        o.first += kAround[abs(i)] * float4(v.x, v.x * v.x, v.yz);
        o.second += kAround[abs(i)] * float4(v.yz * v.x, v.yz * v.yz);
    }
    return o;
}

// The straight line that joins brightness and colour: how steep it is, where it begins, and how far they really go together.
Two psLine(float4 pos : SV_Position) {
    float4 one = 0, two = 0;
    [unroll] for (int i = -3; i <= 3; i++) {
        const int2 at = int2(pos.xy) + int2(0, i), last = (int2(size) >> 1) - 1;
        one += kAround[abs(i)] * within(a, at, last);
        two += kAround[abs(i)] * within(b, at, last);
    }
    const float bright = max(one.y - one.x * one.x, 0) + 1e-4;
    const float2 together = two.xy - one.zw * one.x, tints = max(two.zw - one.zw * one.zw, 0);
    const float2 steep = together / bright, begins = one.zw - steep * one.x, sure = smoothstep(0.3, 0.9, together * together / (bright * (tints + 2.5e-5)));
    Two o;
    o.first = float4(steep.x, begins.x, sure.x, 0);
    o.second = float4(steep.y, begins.y, sure.y, 0);
    return o;
}

float2 psColour(float4 pos : SV_Position) : SV_Target {
    const float4 one = spread(b, pos.xy), two = spread(c, pos.xy);
    const float2 tint = spread(d, pos.xy).xy;
    return clamp(tint + (float2(one.x, two.x) * point_(a, pos.xy).x + float2(one.y, two.y) - tint) * float2(one.z, two.z), -0.5, 0.5);
}

// Where the colour that was found does not agree with what was stored.
float2 psMissing(float4 pos : SV_Position) : SV_Target {
    const float2 off = point_(b, pos.xy).xy - gathered(a, int2(pos.xy)).xy;
    return sign(off) * max(abs(off) - 2 / 255.0, 0);
}

float4 psAgain(float4 pos : SV_Position) : SV_Target {
    const float light = point_(a, pos.xy).w;
    const float2 tint = point_(b, pos.xy).xy + spread(c, pos.xy).xy;
    return float4(brightnessFor(light, shift(tint)), tint, light);
}

// ---------------------------------------------------------------- texture

static const float kSoft[3] = {0.375, 0.25, 0.0625};
static const float kPower[6] = {0.1669, 0.1532, 0.1183, 0.0769, 0.0420, 0.0262};

float4 psSoft(float4 pos : SV_Position) : SV_Target {
    float4 sum = 0;
    [unroll] for (int i = -2; i <= 2; i++) sum += kSoft[abs(i)] * within(a, int2(pos.xy) + i * way, int2(size) - 1);
    return sum;
}

// What is left, and what has been taken away.
Two psBand(float4 pos : SV_Position) {
    Two o;
    o.first = psSoft(pos);
    o.second = point_(b, pos.xy) - o.first;
    return o;
}

float4 psPower(float4 pos : SV_Position) : SV_Target {
    float4 sum = 0;
    [unroll] for (int i = -5; i <= 5; i++) {
        const float4 v = within(a, int2(pos.xy) + int2(i, 0), int2(size) - 1) * 255;
        sum += kPower[abs(i)] * v * v;
    }
    return sum;
}

float4 psGain(float4 pos : SV_Position) : SV_Target {
    float3 power = 0;
    [unroll] for (int i = -5; i <= 5; i++) power += kPower[abs(i)] * within(a, int2(pos.xy) + int2(0, i), int2(size) - 1).xyz;
    const float3 strength = clamp(0.5 * log2(power + 1e-6) + 2.3219, 0, 6), line_ = min(floor(strength), 5), between = smoothstep(0, 1, strength - line_);
    const int3 at = int3(line_) + band * 7;
    return float4(lerp(float3(gains[at.x].x, gains[at.y].y, gains[at.z].y), float3(gains[at.x + 1].x, gains[at.y + 1].y, gains[at.z + 1].y), between) * point_(b, pos.xy).xyz, 0);
}

float4 psSame(float4 pos : SV_Position) : SV_Target { return point_(a, pos.xy); }

// ---------------------------------------------------------------- size

// The browser shows colour half a point too high.
float2 psLower(float4 pos : SV_Position) : SV_Target {
    static const float w[4] = {-0.0625, 0.5625, 0.5625, -0.0625};
    float2 sum = 0;
    [unroll] for (int j = 0; j < 4; j++) sum += w[j] * within(a, int2(pos.xy) + int2(0, j - 2), int2(size) - 1).yz;
    return sum;
}

// Six points in a row around `at` with the weights of Lanczos.
struct Row { int first; float w[6]; };
Row rowAt(float at) {
    Row row;
    const float middle = floor(at);
    row.first = int(middle) - 2;
    float sum = 0;
    [unroll] for (int i = 0; i < 6; i++) {
        const float x = 3.14159265 * (at - middle + 2 - i);
        row.w[i] = abs(x) < 1e-4 ? 1 : 3 * sin(x) * sin(x / 3) / (x * x);
        sum += row.w[i];
    }
    [unroll] for (int j = 0; j < 6; j++) row.w[j] /= sum;
    return row;
}

float4 psWide(float4 pos : SV_Position) : SV_Target {
    const Row row = rowAt(pos.x * size.x / made.x - 0.5);
    float4 sum = 0;
    [unroll] for (int i = 0; i < 6; i++) sum += row.w[i] * within(a, int2(row.first + i, pos.y), int2(size) - 1);
    return sum;
}

float4 tall(float2 pos) {
    const Row row = rowAt(pos.y * size.y / made.y - 0.5);
    float4 sum = 0;
    [unroll] for (int i = 0; i < 6; i++) sum += row.w[i] * within(a, int2(pos.x, row.first + i), int2(made.x, size.y) - 1);
    return sum;
}

float psTallLuma(float4 pos : SV_Position) : SV_Target { return (16 + 219 * tall(pos.xy).x) / 255; }
float2 psTallColour(float4 pos : SV_Position) : SV_Target { return (128 + 224 * tall(pos.xy).xy) / 255; }
