cbuffer Params : register(b0) { float4 tint; };
struct VSOut { float4 pos : SV_Position; float4 col : COLOR; };
VSOut VSMain(float3 pos : POSITION, float4 col : COLOR) {
    VSOut o; o.pos = float4(pos, 1.0); o.col = col; return o;
}
float4 PSMain(VSOut i) : SV_Target { return i.col * tint; }
