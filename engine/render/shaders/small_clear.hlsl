#ifdef SLASH_MSL
cbuffer SmallView : register(b0) {
    uint4 dimensions;
};
RWByteAddressBuffer winners : register(u1);
RWByteAddressBuffer draws : register(u2);
#else
cbuffer SmallView : register(b0, space2) {
    uint4 dimensions;
};
RWByteAddressBuffer winners : register(u0, space1);
RWByteAddressBuffer draws : register(u1, space1);
#endif

[numthreads(64, 1, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    uint slot = id.x + id.y * dimensions.w;
    if (slot < dimensions.x * dimensions.y) {
        winners.Store2(slot * 8u, uint2(0u, 0u));
    }
    if (slot < dimensions.z) {
        draws.Store4(slot * 16u, uint4(0u, 1u, 0u, 0u));
    }
}
