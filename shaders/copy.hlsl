// Compute shader for the D3D12 backend: doubles 256 floats.
RWStructuredBuffer<float> InputBuffer  : register(u0);
RWStructuredBuffer<float> OutputBuffer : register(u1);

[numthreads(64, 1, 1)]
void CSMain(uint3 threadId : SV_DispatchThreadID)
{
    OutputBuffer[threadId.x] = InputBuffer[threadId.x] * 2.0;
}
