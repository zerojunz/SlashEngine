struct VisBarycentrics {
    float3 b;
    float3 db_dx;
    float3 db_dy;
    bool front;
    bool valid;
};

VisBarycentrics eval_vis_barycentrics(float4 c0, float4 c1, float4 c2, float2 pixel_center,
                                      float2 inv_size) {
    VisBarycentrics result;
    result.b = float3(1.0, 0.0, 0.0);
    result.db_dx = (float3)0.0;
    result.db_dy = (float3)0.0;
    result.front = true;
    result.valid = false;
    float max_w = max(abs(c0.w), max(abs(c1.w), abs(c2.w)));
    if (!(max_w > 0.0) || !(inv_size.x > 0.0) || !(inv_size.y > 0.0)) {
        return result;
    }
    float scale = 1.0 / max_w;
    float ndc_x = (pixel_center.x * inv_size.x) * 2.0 - 1.0;
    float ndc_y = 1.0 - (pixel_center.y * inv_size.y) * 2.0;

    float w0 = c0.w * scale;
    float w1 = c1.w * scale;
    float w2 = c2.w * scale;
    float3 r0 = float3(c0.x * scale - ndc_x * w0, c0.y * scale - ndc_y * w0, w0);
    float3 r1 = float3(c1.x * scale - ndc_x * w1, c1.y * scale - ndc_y * w1, w1);
    float3 r2 = float3(c2.x * scale - ndc_x * w2, c2.y * scale - ndc_y * w2, w2);

    float q0 = r1.x * r2.y - r1.y * r2.x;
    float q1 = r2.x * r0.y - r2.y * r0.x;
    float q2 = r0.x * r1.y - r0.y * r1.x;
    float sum = (q0 + q1) + q2;
    if (!(abs(sum) > 1.0e-20)) {
        return result;
    }
    float inv_sum = 1.0 / sum;
    float3 b = float3(q0, q1, q2) * inv_sum;

    float3 ex = float3(r1.y * r2.z - r1.z * r2.y, r2.y * r0.z - r2.z * r0.y,
                       r0.y * r1.z - r0.z * r1.y);
    float3 ey = float3(r1.z * r2.x - r1.x * r2.z, r2.z * r0.x - r2.x * r0.z,
                       r0.z * r1.x - r0.x * r1.z);

    float3 dq_dx = ex * (2.0 * inv_size.x);
    float3 dq_dy = ey * (-2.0 * inv_size.y);
    float ds_dx = (dq_dx.x + dq_dx.y) + dq_dx.z;
    float ds_dy = (dq_dy.x + dq_dy.y) + dq_dy.z;
    float3 db_dx = (dq_dx - b * ds_dx) * inv_sum;
    float3 db_dy = (dq_dy - b * ds_dy) * inv_sum;
    float det_j = db_dx.y * db_dy.z - db_dy.y * db_dx.z;
    if (det_j == 0.0) {
        return result;
    }
    result.b = b;
    result.db_dx = db_dx;
    result.db_dy = db_dy;
    result.front = det_j > 0.0;
    result.valid = true;
    return result;
}
