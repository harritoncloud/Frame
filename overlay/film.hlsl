// Enlarges a film in such a way that YouTube gets the same picture out of it again. The reasons stand in film.cpp.
cbuffer Settings : register(b0) {
    float2 size;        // of the picture that is read
    float2 made;        // of what becomes of it
    int moved;          // whether the stored colour has to be put back in place
    int band;           // which of the three
    float4 more[21];    // x: for each band seven strengths, and how much is added there
    float4 back[25];    // x: what puts the stored colour back in place
    float4 three[21];   // x: the weights of seven points for each of the three that become of one
};
Texture2D<float4> a : register(t0), b : register(t1);

float4 within(Texture2D<float4> t, int2 at) { return t.Load(int3(clamp(at, 0, int2(size) - 1), 0)); }

// Both colours in one picture.
float2 stored(int2 at) { return float2(within(a, at).r, within(b, at).r); }

float2 psStored(float4 pos : SV_Position) : SV_Target {
    const int2 at = int2(pos.xy);
    [branch] if (!moved) return stored(at);
    float2 sum = 0;
    [unroll] for (int j = -2; j <= 2; j++) [unroll] for (int i = -2; i <= 2; i++) sum += back[j * 5 + i + 12].x * stored(at + int2(i, j));
    return sum;
}

// What is left of the brightness without its finest detail, and that detail.
struct Two { float left : SV_Target0, taken : SV_Target1; };
Two psBand(float4 pos : SV_Position) {
    static const float w[3] = {0.375, 0.25, 0.0625};
    Two o;
    o.left = 0;
    [unroll] for (int j = -2; j <= 2; j++) [unroll] for (int i = -2; i <= 2; i++) o.left += w[abs(i)] * w[abs(j)] * within(a, int2(pos.xy) + (int2(i, j) << band)).x;
    o.taken = within(a, int2(pos.xy)).x - o.left;
    return o;
}

// How strong the detail is around a point: the square of it, first along the rows, then along the columns.
static const float kAround[6] = {0.1669, 0.1532, 0.1183, 0.0769, 0.0420, 0.0262};
float psPower(float4 pos : SV_Position) : SV_Target {
    float sum = 0;
    [unroll] for (int i = -5; i <= 5; i++) {
        const float v = within(a, int2(pos.xy) + int2(i, 0)).x * 255 * 255 / 219;  // as a screen shows it
        sum += kAround[abs(i)] * v * v;
    }
    return sum;
}

float psMore(float4 pos : SV_Position) : SV_Target {
    float power = 0;
    [unroll] for (int i = -5; i <= 5; i++) power += kAround[abs(i)] * within(a, int2(pos.xy) + int2(0, i)).x;
    const float strength = clamp(0.5 * log2(power + 1e-6) + 2.3219, 0, 6), low = min(floor(strength), 5);
    const int at = band * 7 + int(low);
    return lerp(more[at].x, more[at + 1].x, smoothstep(0, 1, strength - low)) * within(b, int2(pos.xy)).x;
}

// A quarter of a point down, with four points of a column and the weights of Catmull and Rom.
float2 psLower(float4 pos : SV_Position) : SV_Target {
    static const float w[4] = {-0.0234375, 0.2265625, 0.8671875, -0.0703125};
    float2 sum = 0;
    [unroll] for (int j = 0; j < 4; j++) sum += w[j] * within(a, int2(pos.xy) + int2(0, j - 2)).xy;
    return sum;
}

// Up to seven points in a row that make the one at `pos`: with the weights that fit to the site if it is to be three
// times as large, else with those of Lanczos.
struct Row { int first; float w[7]; };
Row rowAt(float pos, float from, float to) {
    Row row;
    int i;
    [branch] if (to == 3 * from) {
        const uint n = uint(pos);
        row.first = int(n / 3) - 3;
        [unroll] for (i = 0; i < 7; i++) row.w[i] = three[n % 3 * 7 + i].x;
    } else {
        const float at = pos * from / to - 0.5, middle = floor(at);
        row.first = int(middle) - 2;
        row.w[6] = 0;
        float sum = 0;
        [unroll] for (i = 0; i < 6; i++) {
            const float x = 3.14159265 * (at - middle + 2 - i);
            row.w[i] = abs(x) < 1e-4 ? 1 : 3 * sin(x) * sin(x / 3) / (x * x);
            sum += row.w[i];
        }
        [unroll] for (i = 0; i < 6; i++) row.w[i] /= sum;
    }
    return row;
}

// With what is added to the picture, if there is something.
float4 psWide(float4 pos : SV_Position) : SV_Target {
    const Row row = rowAt(pos.x, size.x, made.x);
    float4 sum = 0;
    [unroll] for (int i = 0; i < 7; i++) sum += row.w[i] * (within(a, int2(row.first + i, pos.y)) + within(b, int2(row.first + i, pos.y)));
    return sum;
}

float4 psTall(float4 pos : SV_Position) : SV_Target {
    const Row row = rowAt(pos.y, size.y, made.y);
    float4 sum = 0;
    [unroll] for (int i = 0; i < 7; i++) sum += row.w[i] * a.Load(int3(pos.x, clamp(row.first + i, 0, int(size.y) - 1), 0));
    return sum;
}
