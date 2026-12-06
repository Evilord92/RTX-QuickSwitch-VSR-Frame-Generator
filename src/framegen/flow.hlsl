// Motion-compensated frame interpolation. Motion is estimated once per source
// pair on a 16-pixel grid; all intermediate phases reuse the same field.
Texture2D<float4> previous : register(t0);
Texture2D<float4> current : register(t1);
Texture2D<float4> vectors : register(t2);
SamplerState linearClamp : register(s0);
cbuffer Parameters : register(b0) { float2 pixel; float phase; float padding; };

struct Vertex { float4 position : SV_Position; float2 uv : TEXCOORD; };
Vertex Fullscreen(uint id : SV_VertexID) {
    Vertex v;
    v.uv = float2((id << 1) & 2, id & 2);
    v.position = float4(v.uv * float2(2,-2) + float2(-1,1), 0, 1);
    return v;
}
float luminance(float3 color) { return dot(color, float3(0.2126,0.7152,0.0722)); }
float Difference(float2 uv, float2 offset, float lod) {
    // Backward motion at a current-frame pixel, in texture coordinates.
    float3 a = previous.SampleLevel(linearClamp, uv + offset * pixel, lod).rgb;
    float3 b = current.SampleLevel(linearClamp, uv, lod).rgb;
    return abs(luminance(a)-luminance(b)) + 0.1 * dot(abs(a-b), float3(1,1,1));
}
float Cost(float2 uv, float2 offset, float lod) {
    float2 stepUV = pixel * (2 + exp2(lod));
    return Difference(uv,offset,lod)
        + Difference(uv+stepUV,offset,lod) + Difference(uv-stepUV,offset,lod)
        + Difference(uv+float2(stepUV.x,-stepUV.y),offset,lod)
        + Difference(uv+float2(-stepUV.x,stepUV.y),offset,lod)
        + length(offset)*0.0004;
}
float4 Estimate(Vertex v) : SV_Target {
    float2 motion = 0;
    [loop] for (int stage=4; stage>=0; --stage) {
        float2 origin = motion;
        float lod = max(0,stage-1);
        float best = Cost(v.uv, origin, lod);
        [loop] for (int y=-1; y<=1; ++y) [loop] for (int x=-1; x<=1; ++x) {
            float2 candidate = origin + float2(x,y)*exp2(stage);
            float score = Cost(v.uv,candidate,lod);
            if (score < best) { best=score; motion=candidate; }
        }
    }
    return float4(motion*pixel, 0, 1);
}
// Pick a motion vector that matches this pixel, preserving moving silhouettes.
float4 MotionAtPixel(Vertex v) : SV_Target {
    float2 size; vectors.GetDimensions(size.x,size.y);
    float2 best=0;
    float3 c=current.SampleLevel(linearClamp,v.uv,0).rgb;
    float err=length(previous.SampleLevel(linearClamp,v.uv,0).rgb-c);
    [unroll] for(int y=0;y<2;++y) [unroll] for(int x=0;x<2;++x) {
        int2 cell=clamp(int2(floor(v.uv*size-.5))+int2(x,y),int2(0,0),int2(size)-1);
        float2 m=vectors.Load(int3(cell,0)).xy;
        float cost=length(previous.SampleLevel(linearClamp,v.uv+m,0).rgb-c)+length(m)*.05;
        if(cost<err) {err=cost;best=m;}
    }
    return float4(best,0,1);
}
float4 BlitFrame(Vertex v) : SV_Target {
    return float4(current.SampleLevel(linearClamp,v.uv,0).rgb,1);
}
