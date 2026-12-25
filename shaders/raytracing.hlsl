// DXR shader library: ray generation, miss and triangle closest-hit exports.
struct RayPayload {
    float4 color;
};

RaytracingAccelerationStructure gSceneAS : register(t0);
RWTexture2D<float4> gOutputImage : register(u1);

[shader("raygeneration")]
void RayGenMain() {
    uint2 pixel = DispatchRaysIndex().xy;
    float2 dimensions = DispatchRaysDimensions().xy;
    float2 uv = (pixel + 0.5f) / dimensions * 2.0f - 1.0f;

    RayDesc ray;
    ray.Origin = float3(uv, 1.0f);
    ray.Direction = normalize(float3(0.0f, 0.0f, -1.0f));
    ray.TMin = 0.0f;
    ray.TMax = 100.0f;

    RayPayload payload;
    payload.color = float4(0.0f, 0.0f, 0.0f, 1.0f);
    TraceRay(gSceneAS, RAY_FLAG_NONE, 0xff, 0, 0, 0, ray, payload);
    gOutputImage[pixel] = payload.color;
}

[shader("miss")]
void MissMain(inout RayPayload payload) {
    payload.color = float4(0.0f, 0.25f, 0.0f, 1.0f);
}

[shader("closesthit")]
void ClosestHitMain(inout RayPayload payload,
                    in BuiltInTriangleIntersectionAttributes attributes) {
    payload.color = float4(1.0f, 0.0f, 0.0f, 1.0f);
}
