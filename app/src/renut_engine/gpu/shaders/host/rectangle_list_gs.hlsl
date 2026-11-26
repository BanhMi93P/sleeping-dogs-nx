// Xenos rectangle lists: every three vertices are three corners of a screen
// rectangle and the GPU makes the fourth. The host draws them as triangle lists
// through this shader, which emits each rectangle as a two-triangle strip.
//
// The three corners do not come in a fixed order. N&B's D3D writes its own
// (ClearRects_D3D, 0x821D3D20) as (left, top), (right, top), (right, bottom),
// the right angle at the second; N&B's full-screen passes draw (-1, 1),
// (1, 1), (-1, -1), the right angle at the first. So the shader finds the
// corner whose two edges are perpendicular, and the fourth corner is the one
// across the diagonal from it.
//
// The vertex layout is what XenosRecomp (RENUT_RECOMP) writes for every vertex
// shader and pixel shader: the position, then the 25 interpolators in this
// order, then the point sprite coordinate and size (see point_sprite_gs.hlsl).
// SPIR-V matches stages by location, which follows the order.

struct Vertex
{
    float4 position : SV_Position;
    float4 texcoord[16] : TEXCOORD0;
    float4 color[2] : COLOR0;
    float4 normal[3] : NORMAL0;
    float4 tangent : TANGENT0;
    float4 binormal : BINORMAL0;
    float4 fog : FOG0;  // kameo-nx (2026-11-04): see point_sprite_gs.hlsl
    float4 position2 : POSITION2;  // renut-ultimate: see point_sprite_gs.hlsl
    float2 pointCoord : POINTCOORD;
    float pointSize : POINTSIZE;
    // renut-ultimate (the user clip plane, every vertex shader writes it): passed through, so the GPU clips the sprite with it.
    float clipDistance : SV_ClipDistance0;
};

// ilomilo-nx (2026-11-25, ilomilo_renut_gs_no_clip): rectangle_list_noclip_gs.hlsl defines RENUT_GS_NO_CLIP and
// includes this file: the same rectangles with no clip distance written (avoids three local Vertex copies via EMIT_*).
#if defined(RENUT_GS_NO_CLIP)
struct OutVertex
{
    float4 position : SV_Position;
    float4 texcoord[16] : TEXCOORD0;
    float4 color[2] : COLOR0;
    float4 normal[3] : NORMAL0;
    float4 tangent : TANGENT0;
    float4 binormal : BINORMAL0;
    float4 fog : FOG0;
    float4 position2 : POSITION2;
    float2 pointCoord : POINTCOORD;
    float pointSize : POINTSIZE;
};
#else
typedef Vertex OutVertex;
#endif

float2 ScreenPosition(float4 pos)
{
    return pos.xy / pos.w;
}

// How far the corner at p is from a right angle: 0 when its edges to a and b
// are perpendicular; the other two corners of a rectangle are acute.
float Skew(float2 p, float2 a, float2 b)
{
    return abs(dot(a - p, b - p));
}

// Emit directly from input[idx] without passing Vertex structs by value: passing input[0..2] to helper functions
// makes DXC/SPIRV-Cross materialize three full local Vertex copies at entry, overflowing uam's geometry shader limit
// once SV_ClipDistance0 is present alongside FOG0 and POSITION2.
#if !defined(RENUT_GS_NO_CLIP)
#define EMIT_CORNER_CLIP(idx) v.clipDistance = input[idx].clipDistance;
#define EMIT_OPPOSITE_CLIP(a, b, c) d.clipDistance = input[a].clipDistance + input[b].clipDistance - input[c].clipDistance;
#else
#define EMIT_CORNER_CLIP(idx)
#define EMIT_OPPOSITE_CLIP(a, b, c)
#endif

#define EMIT_CORNER(idx) do { \
    OutVertex v; \
    v.position = input[idx].position; \
    [unroll] for (uint i = 0; i < 16; ++i) v.texcoord[i] = input[idx].texcoord[i]; \
    [unroll] for (uint j = 0; j < 2; ++j) v.color[j] = input[idx].color[j]; \
    [unroll] for (uint k = 0; k < 3; ++k) v.normal[k] = input[idx].normal[k]; \
    v.tangent = input[idx].tangent; \
    v.binormal = input[idx].binormal; \
    v.fog = input[idx].fog; \
    v.position2 = input[idx].position2; \
    v.pointCoord = input[idx].pointCoord; \
    v.pointSize = input[idx].pointSize; \
    EMIT_CORNER_CLIP(idx) \
    output.Append(v); \
} while (false)

// a + b - c for every output: the corner across the diagonal a-b from c.
#define EMIT_OPPOSITE(a, b, c) do { \
    OutVertex d; \
    d.position = input[a].position + input[b].position - input[c].position; \
    [unroll] for (uint i = 0; i < 16; ++i) \
        d.texcoord[i] = input[a].texcoord[i] + input[b].texcoord[i] - input[c].texcoord[i]; \
    [unroll] for (uint j = 0; j < 2; ++j) \
        d.color[j] = input[a].color[j] + input[b].color[j] - input[c].color[j]; \
    [unroll] for (uint k = 0; k < 3; ++k) \
        d.normal[k] = input[a].normal[k] + input[b].normal[k] - input[c].normal[k]; \
    d.tangent = input[a].tangent + input[b].tangent - input[c].tangent; \
    d.binormal = input[a].binormal + input[b].binormal - input[c].binormal; \
    d.fog = input[a].fog + input[b].fog - input[c].fog; \
    d.position2 = input[a].position2 + input[b].position2 - input[c].position2; \
    d.pointCoord = input[a].pointCoord + input[b].pointCoord - input[c].pointCoord; \
    d.pointSize = input[a].pointSize + input[b].pointSize - input[c].pointSize; \
    EMIT_OPPOSITE_CLIP(a, b, c) \
    output.Append(d); \
} while (false)

// The strip from the right angle c, then a and b, then the corner across the diagonal a-b.
#define EMIT_RECT(c, a, b) do { \
    EMIT_CORNER(c); \
    EMIT_CORNER(a); \
    EMIT_CORNER(b); \
    EMIT_OPPOSITE(a, b, c); \
} while (false)

[maxvertexcount(4)]
void main(triangle Vertex input[3], inout TriangleStream<OutVertex> output)
{
    const float2 p0 = ScreenPosition(input[0].position);
    const float2 p1 = ScreenPosition(input[1].position);
    const float2 p2 = ScreenPosition(input[2].position);
    const float s0 = Skew(p0, p1, p2);
    const float s1 = Skew(p1, p2, p0);
    const float s2 = Skew(p2, p0, p1);
    uint corner = 0;
    if (s1 < s0 && s1 <= s2)
        corner = 1;
    else if (s2 < s0 && s2 < s1)
        corner = 2;

    if (corner == 0)
        EMIT_RECT(0, 1, 2);
    else if (corner == 1)
        EMIT_RECT(1, 2, 0);
    else
        EMIT_RECT(2, 0, 1);
}
