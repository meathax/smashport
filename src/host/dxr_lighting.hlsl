// DXR 1.1 inline ray tracing for the presentation-only room lighting.
// Cabinet projection: world (x, y, z) appears at screen (x, y - z).
// Output (HDR, 2048x1024):
//   hiRes mode (world.w & 8, w <= 560 && h <= 256):
//     [0, w*2) x [0, h*2)          : 2x supersampled ground/wall irradiance, a = AO
//     [0, w*2) x [512, 512+h*2)    : 2x supersampled ground/wall specular
//     [1152, 1152+w) x [0, h)      : native sprite irradiance, a = sprite tag
//     [1152, 1152+w) x [256, 256+h): native sprite specular
//     [1152, 1152+w) x [512, 512+h): full native-res focused volumetric in-scatter
//   fallback mode (w > 560 || h > 256):
//     [0, w) x [0, h)              : native ground/wall irradiance, a = AO
//     [0, w) x [512, 512+h)        : native ground/wall specular
//     [1024, 1024+w) x [0, h)      : native sprite irradiance, a = sprite tag
//     [1024, 1024+w) x [512, 512+h): native sprite specular
#define MAX_LIGHTS 80
struct Light {
    float4 pos;   // xyz, radius
    float4 color; // rgb, intensity
    float4 dir;   // spot axis, cos outer (<= -1 omni)
    float4 shape; // cos inner, source size, pattern, shadow samples
};
cbuffer Scene : register(b0) {
    float4 extent;    // width, height, wing offset, arcade frame
    float4 floorRect; // current room floor in light-map space
    float4 ambient;   // rgb, floor gloss
    float4 world;     // camera x, camera y, light count, flags (1 coverage, 2 spec, 4 owners, 8 hiRes 2x)
    float4 tone;      // actor floor, occlusion strength, first boss + 1, actor count
    float4 previousFloor, previousAmbient, previousTone; // old tone.z is light count
    float4 fog;       // on, column height, samples, light-map x origin
    float4 temporal;  // history weight (0 = none: camera, room or size changed)
    // Tone match (room_exposure): the art is already painted under light, so
    // irradiance is normalised to ~1 per surface class.
    float4 exposure;  // floor, rear wall, margins (sides and front lip), light chroma kept
    float4 balance;   // rgb: removes most of the rig's average colour cast
    float4 previousExposure, previousBalance;
    Light lights[MAX_LIGHTS];
};
RaytracingAccelerationStructure scene : register(t0);
ByteAddressBuffer coverage : register(t1);
StructuredBuffer<float4> actors : register(t2);
RWTexture2D<float4> lightMap : register(u0);

static const uint NoSelf = 0xffffffffu;
static const uint SpriteSurface = 0xfffffffeu;
static const float3 ViewDir = float3(0, .70710678, .70710678);
static const float Pi = 3.14159265;
static const float Tau = 6.2831853;
static const float3 Luma = float3(.2126, .7152, .0722);

uint hashU(uint x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}
float hash2(float2 p) {
    int2 q = int2(floor(p));
    return float(hashU(uint(q.x) * 1597334677u ^ uint(q.y) * 3812015801u) & 0xffffff) / 16777216.;
}
// Spatiotemporal Interleaved Gradient Noise (blue-noise spectrum) driven by the
// deterministic arcade frame, world-locked during camera pans.
float blueNoise(float2 p, float frame) {
    float2 q = floor(p) + 5.588238 * frac(frame * 0.61803398875);
    return frac(52.9829189 * frac(0.06711056 * q.x + 0.00583715 * q.y));
}
float vnoise(float2 p) {
    float2 i = floor(p), f = frac(p), s = f * f * (3 - 2 * f);
    float a = hash2(i), b = hash2(i + float2(1, 0)), c = hash2(i + float2(0, 1)), d = hash2(i + 1);
    return lerp(lerp(a, b, s.x), lerp(c, d, s.x), s.y);
}
bool spriteAt(int2 p) {
    if (any(p < 0) || p.x >= int(extent.x) || p.y >= int(extent.y)) return false;
    uint bits = coverage.Load((uint(p.y) * 32 + (uint(p.x) >> 5)) * 4);
    return ((bits >> (uint(p.x) & 31)) & 1) != 0;
}
uint spriteOwner(int2 pixel){
    uint address=(uint(extent.y)*32+uint(pixel.y)*256+(uint(pixel.x)>>2))*4;
    return (coverage.Load(address)>>((uint(pixel.x)&3)*8))&255;
}
float3 spriteRgb(int2 pixel) {
    if (any(pixel < 0) || pixel.x >= int(extent.x) || pixel.y >= int(extent.y)) return 0;
    uint address = (uint(extent.y) * 288u + uint(pixel.y) * 256u + (uint(pixel.x) >> 1)) * 4u;
    uint packed = (coverage.Load(address) >> ((uint(pixel.x) & 1u) * 16u)) & 0xffffu;
    return float3(float((packed >> 11) & 31u) / 31.0,
                  float((packed >> 5) & 63u) / 63.0,
                  float(packed & 31u) / 31.0);
}
// Card-local u (across) and v (up) map back to the displayed sprite pixel.
bool silhouette(uint id, float3 local) {
    float4 r = actors[id * 3];
    float u = local.x, v = local.z;
    if ((uint(world.w) & 1) == 0) {
        float2 q = float2((u - .5) / .42, (v - .48) / .52);
        return dot(q, q) < 1;
    }
    int2 pixel=int2(floor(r.x + u * r.y), floor(r.z - v * r.w - .001));
    if(!spriteAt(pixel))return false;
    if((uint(world.w)&4)!=0){
        uint bank=spriteOwner(pixel);
        if(bank!=uint(actors[id*3+1].x))return false;
    }
    return true;
}
bool spriteInside(int2 q, uint owner, bool checkOwner) {
    if (any(q < 0) || q.x >= int(extent.x) || q.y >= int(extent.y)) return false;
    if (checkOwner && owner > 0) return spriteOwner(q) == owner;
    return spriteAt(q) && (!checkOwner || spriteOwner(q) == owner);
}
// True 2.5D sprite relief normal: multi-ring SDF silhouette volume inflation
// fused with 3x3 Scharr luminance detail (armor seams, muscles, gun barrels,
// rivets) purely from continuous sprite pixels — zero seam lines across parts.
float3 spriteReliefNormal(int2 px, uint owner, bool checkOwner, bool hasColor, out float3 rgbOut) {
    float2 gradNear = 0, gradFar = 0;
    uint innerMask = 0;
    [unroll] for (int dy = -2; dy <= 2; ++dy) {
        [unroll] for (int dx = -2; dx <= 2; ++dx) {
            if (dx == 0 && dy == 0) continue;
            int2 q = px + int2(dx, dy);
            bool inside = spriteInside(q, owner, checkOwner);
            if (inside) {
                if (abs(dx) <= 1 && abs(dy) <= 1)
                    innerMask |= 1u << uint((dy + 1) * 3 + (dx + 1));
            } else {
                float2 d = float2(dx, dy);
                gradNear += d / dot(d, d);
            }
        }
    }
    // Outer ring (r ~ 4..6) inflates wide torsos, limbs, orbs and boss hulls smoothly.
    static const int2 ring[8] = {
        int2(5, 0), int2(-5, 0), int2(0, 5), int2(0, -5),
        int2(4, 4), int2(-4, 4), int2(4, -4), int2(-4, -4)
    };
    [unroll] for (uint k = 0; k < 8; ++k) {
        int2 q = px + ring[k];
        if (!spriteInside(q, owner, checkOwner))
            gradFar += float2(ring[k]) / dot(float2(ring[k]), float2(ring[k]));
    }
    float2 grad = gradNear * 0.34 + gradFar * 0.58;
    rgbOut = hasColor ? spriteRgb(px) : float3(0.5, 0.5, 0.5);
    if (hasColor) {
        float c0 = dot(rgbOut, Luma);
        float s[9];
        [unroll] for (int ly = -1; ly <= 1; ++ly) {
            [unroll] for (int lx = -1; lx <= 1; ++lx) {
                int idx = (ly + 1) * 3 + (lx + 1);
                if (idx == 4) { s[4] = c0; continue; }
                bool inside = ((innerMask >> uint(idx)) & 1u) != 0;
                s[idx] = inside ? dot(spriteRgb(px + int2(lx, ly)), Luma) : c0;
            }
        }
        float gx = (3. * s[2] + 10. * s[5] + 3. * s[8]) - (3. * s[0] + 10. * s[3] + 3. * s[6]);
        float gy = (3. * s[6] + 10. * s[7] + 3. * s[8]) - (3. * s[0] + 10. * s[1] + 3. * s[2]);
        grad += clamp(float2(-gx, -gy) * 0.24, -0.65, 0.65);
    }
    return normalize(float3(grad.x, 0.64 + grad.y * 0.24, 0.64 - grad.y * 0.16));
}
// Continuous per-pixel world elevation above the sprite's own foot line so low
// fires/explosions under-light boots & chins while spotlights rim-light heads.
float spriteLocalZ(int2 px, uint owner, bool checkOwner) {
    float z = 1.0;
    [unroll] for (int step = 1; step <= 13; ++step) {
        int2 q = px + int2(0, step * 2);
        if (spriteInside(q, owner, checkOwner)) z = float(step * 2) + 1.0;
        else break;
    }
    return clamp(z, 2.0, 26.0);
}
// Visibility query. For ungrouped continuous sprites (SpriteSurface), allow
// shadows from assembled bosses and walls only when well inside the floor so
// bosses cast real shadows onto players/grunts without slicing Cobra's head.
float visibility(float3 origin, float3 dir, float tmax, uint self, uint occluders) {
    uint mask = occluders;
    if (self == SpriteSurface) {
        if (origin.y < floorRect.y + 16.0) return 1.0;
        mask = (occluders & ~1u) | (tone.z > 0 ? 8u : 0u);
    }
    RayDesc ray;
    ray.Origin = origin; ray.Direction = dir; ray.TMin = .02; ray.TMax = max(.03, tmax);
    if ((mask & 9u) == 0) {
        RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(scene, RAY_FLAG_NONE, mask, ray);
        q.Proceed();
        return q.CommittedStatus() == COMMITTED_NOTHING ? 1. : 0.;
    }
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(scene, RAY_FLAG_NONE, mask, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            uint id = q.CandidateInstanceID();
            if (id == self) continue;
            if (self < SpriteSurface && actors[self*3+1].w>0 && actors[id*3+1].w==actors[self*3+1].w) continue;
            float3 local = q.CandidateObjectRayOrigin() + q.CandidateObjectRayDirection() * q.CandidateTriangleRayT();
            if (silhouette(id, local)) q.CommitNonOpaqueTriangleHit();
        }
    }
    return q.CommittedStatus() == COMMITTED_NOTHING ? 1. : 0.;
}
// Distance to the first occluder along a ray, or -1 when clear (contact hardening).
float blockerT(float3 origin, float3 dir, float tmax, uint self, uint occluders) {
    uint mask = occluders;
    if (self == SpriteSurface) {
        if (origin.y < floorRect.y + 16.0) return -1.0;
        mask = (occluders & ~1u) | (tone.z > 0 ? 8u : 0u);
    }
    RayDesc ray;
    ray.Origin = origin; ray.Direction = dir; ray.TMin = .02; ray.TMax = max(.03, tmax);
    if ((mask & 9u) == 0) {
        RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(scene, RAY_FLAG_NONE, mask, ray);
        q.Proceed();
        return q.CommittedStatus() == COMMITTED_NOTHING ? -1. : q.CommittedRayT();
    }
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(scene, RAY_FLAG_NONE, mask, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            uint id = q.CandidateInstanceID();
            if (id == self) continue;
            if (self < SpriteSurface && actors[self*3+1].w>0 && actors[id*3+1].w==actors[self*3+1].w) continue;
            float3 local = q.CandidateObjectRayOrigin() + q.CandidateObjectRayDirection() * q.CandidateTriangleRayT();
            if (silhouette(id, local)) q.CommitNonOpaqueTriangleHit();
        }
    }
    return q.CommittedStatus() == COMMITTED_NOTHING ? -1. : q.CommittedRayT();
}
// Temporal stabiliser: blends small per-frame sampling differences toward history,
// while passing real illumination changes (moving actors, blasts) straight through.
float4 stabilise(uint2 at, float4 cur) {
    if (temporal.x <= 0) return cur;
    float4 prev = lightMap[at];
    float3 d = abs(cur.rgb - prev.rgb);
    float k = temporal.x * (1 - smoothstep(.035, .24, max(d.r, max(d.g, d.b))));
    return float4(lerp(cur.rgb, prev.rgb, k), lerp(cur.a, prev.a, k));
}
float gobo(uint pattern, float3 P, Light L, float t) {
    float2 w = P.xy + world.xy;
    if (pattern == 1) { // canopy: leaves drift across the sun
        float2 c = w * .075 + float2(t * .0021, t * .0013);
        float n = vnoise(c) * .6 + vnoise(c * 2.3 + 7.1) * .4;
        return lerp(.42, 1.15, smoothstep(.34, .64, n));
    }
    if (pattern == 2) { // ceiling fan blades turning under the lamp
        float2 d = P.xy - L.pos.xy;
        float a = (dot(d, d) > 1e-6 ? atan2(d.y, d.x) : 0.0) + t * .055;
        float blade = abs(frac(a * 3 / Tau) - .5) * 2;
        return lerp(.32, 1.08, smoothstep(.22, .42, blade) * saturate(length(d) * .08));
    }
    if (pattern == 3) { // mirror ball: rotating sparkle field
        float2 d = P.xy - L.pos.xy;
        float a = (dot(d, d) > 1e-6 ? atan2(d.y, d.x) : 0.0) + t * .012, r = length(d);
        float2 cell = float2(a * 11, r * .07), idc = floor(cell), f = frac(cell) - .5;
        float on = step(.52, hash2(idc + 31));
        float s = saturate(1 - length(f) * 3.1);
        return .3 + 2.2 * on * s * s;
    }
    if (pattern == 4) { // caustic shimmer from a leaking tank
        float2 c = w * .055 + t * .009;
        float n = abs(vnoise(c) - vnoise(c * 1.7 + 3.3 + t * .007));
        return .55 + 1.15 * saturate(1 - n * 4.5);
    }
    if (pattern == 5) { // overhead broadcast studio truss & gliding camera crane
        float2 g = frac(w * float2(.0115, .0165));
        float barX = smoothstep(.04, .11, abs(g.x - .5));
        float barY = smoothstep(.04, .10, abs(g.y - .5));
        float cross = smoothstep(.03, .09, abs(frac((w.x + w.y) * .014) - .5));
        float truss = lerp(.76, 1.05, min(min(barX, barY), lerp(.82, 1.0, cross)));
        // Slow gliding broadcast crane shadow passing across the stage floor.
        float cranePos = frac(t * .00065) * 640.0 - 80.0;
        float craneArm = smoothstep(4.0, 14.0, abs((w.x * .86 + w.y * .22) - cranePos));
        return truss * lerp(.80, 1.0, craneArm);
    }
    return 1;
}
// Precomputed Vogel disk coordinates ordered as {7, 3, 5, 1, 6, 2, 4, 0}.
static const float2 diskUnit[8] = {
    float2(-0.44627131, -0.85926825),
    float2( 0.40244448,  0.52491756),
    float2( 0.69960493, -0.44503139),
    float2(-0.31929009,  0.29249588),
    float2(-0.23400416,  0.87048380),
    float2( 0.04887247, -0.55687654),
    float2(-0.73853511, -0.13063646),
    float2( 0.25000000,  0.00000000)
};
float shadowRay(float3 P, float3 N, float3 target, uint self, uint occluders) {
    float3 d = target - P;
    float len = max(length(d), 1e-3);
    return visibility(P + N * .35, d / len, len - .5, self, occluders);
}
// Physically-based GGX microfacet specular + RGB Schlick Fresnel (true colored metals).
float3 ggxSpec3(float3 N, float3 L, float roughness, float3 f0) {
    float NoL = saturate(dot(N, L));
    if (NoL <= 0) return 0;
    float3 H = L + ViewDir;
    float hLen = length(H);
    if (hLen < 1e-4) return 0;
    H /= hLen;
    float NoH = saturate(dot(N, H));
    float NoV = max(dot(N, ViewDir), 0.08);
    float VoH = saturate(dot(ViewDir, H));
    float a = roughness * roughness;
    float a2 = a * a;
    float denom = NoH * NoH * (a2 - 1.0) + 1.0;
    float D = a2 / (Pi * denom * denom + 1e-5);
    float k = (roughness + 1.0);
    k = (k * k) * 0.125;
    float Gv = NoV / (NoV * (1.0 - k) + k);
    float Gl = NoL / (NoL * (1.0 - k) + k);
    float omv = 1.0 - VoH;
    float omv2 = omv * omv;
    float3 F = f0 + (1.0 - f0) * (omv2 * omv2 * omv);
    return min((D * Gv * Gl * F) / (4.0 * NoV * NoL + 1e-4) * NoL, 3.8);
}
static const float ShadowSkip = .04, ShadowHard = .15;
bool isDynamicLight(Light L) { return (uint(L.shape.z) & 16u) != 0; }
// Filmed fire floods the floor and the walls with light, not the room with haze or the figures with white gloss.
bool isFlame(Light L) { return (uint(L.shape.z) & 32u) != 0; }
bool isBlast(Light L) { return (uint(L.shape.z) & 64u) != 0; }
// Lightweight diffuse-only importance estimate for shadow budgeting, plus
// activeMask of lights that can contribute at P (and dynP when !sameDynPos).
float lightBudget(uint first, uint limit, float3 P, float3 N, bool sameDynPos, out uint2 activeMask) {
    float total = 0;
    activeMask = 0;
    uint count = min(limit - first, 64u);
    for (uint k = 0; k < count; ++k) {
        Light L = lights[first + k];
        uint bit = 1u << (k & 31u);
        bool keepDyn = !sameDynPos && isDynamicLight(L);
        if (keepDyn) {
            if (k < 32u) activeMask.x |= bit;
            else activeMask.y |= bit;
        }
        float3 delta = L.pos.xyz - P;
        float d2 = dot(delta, delta);
        if (d2 >= L.pos.w * L.pos.w) continue;
        float dist = max(sqrt(d2), .25);
        float x = dist / L.pos.w;
        if (x >= 1) continue;
        float x2 = x * x, win = saturate(1 - x2 * x2);
        float att = L.color.w * win * win / (1 + x2 * 5);
        float3 dir = delta / dist;
        if (L.dir.w > -1) {
            float cone = smoothstep(L.dir.w, L.shape.x, dot(-dir, L.dir.xyz));
            if (cone <= 0) continue;
            att *= cone;
        }
        if (!keepDyn) {
            if (k < 32u) activeMask.x |= bit;
            else activeMask.y |= bit;
        }
        float wrap = saturate((dot(N, dir) + .12) / 1.12);
        total += att * wrap * dot(L.color.rgb, Luma);
    }
    return total;
}
void sideWallSurface(float2 px, float4 f, float3 baseP, float3 baseN, out float3 P, out float3 N) {
    P = baseP; N = baseN;
    if (f.z <= 0 || f.w <= 0) return;
    if (px.y >= f.y && px.y < f.y + f.w) {
        if (px.x < f.x && px.x >= f.x - 30) {
            P = float3(px.x, px.y, min(f.x - px.x, 30.0) * 0.65);
            N = normalize(float3(0.70, 0.0, 0.71));
        } else if (px.x >= f.x + f.z && px.x < f.x + f.z + 30) {
            P = float3(px.x, px.y, min(px.x - (f.x + f.z), 30.0) * 0.65);
            N = normalize(float3(-0.70, 0.0, 0.71));
        }
    }
}
void shadeLight(uint i, float3 P, float3 N, float3 dynP, float3 dynN, uint self, float gloss, float roughness, float3 f0,
                float2 seed, float time, uint occluders, float budget, bool rimBackscatter,
                inout float3 diffuse, inout float3 spec, inout float3 dynDiffuse, inout float3 dynSpec) {
    Light L = lights[i];
    bool isDyn = isDynamicLight(L);
    float3 sP = isDyn ? dynP : P;
    float3 sN = isDyn ? dynN : N;
    float3 delta = L.pos.xyz - sP;
    float d2 = dot(delta, delta);
    if (d2 >= L.pos.w * L.pos.w) return;
    float dist = max(sqrt(d2), .25);
    float3 dir = delta / dist;
    float x = dist / L.pos.w;
    if (x >= 1) return;
    float x2 = x * x, win = saturate(1 - x2 * x2);
    float att = L.color.w * win * win / (1 + x2 * (isDyn ? 4.2 : 5.0));
    if (L.dir.w > -1) {
        att *= smoothstep(L.dir.w, L.shape.x, dot(-dir, L.dir.xyz));
        if (att <= 0) return;
    }
    if (rimBackscatter && isFlame(L)) att *= .5;   // a figure keeps its own colours
    float wrap = isDyn
        ? saturate((dot(sN, dir) + (rimBackscatter ? .28 : .14)) / (rimBackscatter ? 1.28 : 1.14))
        : saturate((dot(sN, dir) + .12) / 1.12);
    float3 s = gloss > 0 ? gloss * ggxSpec3(sN, dir, roughness, f0) : 0;
    float sPeak = max(s.r, max(s.g, s.b));
    // Grazing Fresnel rim when a bright light/fire/blast sits behind or beside a sprite.
    float rim = 0;
    if (rimBackscatter) {
        if (isDyn) {
            float fresnel = pow(1.0 - saturate(dot(sN, ViewDir)), 1.85);
            float back = saturate(0.82 - dot(sN, dir) * 0.58) * saturate(dot(-dir, ViewDir) + 0.78);
            rim = fresnel * back * (L.dir.w > -1 ? 1.15 : 0.70);
        } else {
            float fresnel = pow(1.0 - saturate(dot(sN, ViewDir)), 2.8);
            float back = saturate(0.58 - dot(sN, dir) * 0.5) * saturate(dot(-dir, ViewDir) + 0.62);
            rim = fresnel * back * 0.48;
        }
    }
    if (att * (wrap + sPeak + rim) < .0025) return;
    const float share = att * (wrap + sPeak) * dot(L.color.rgb, Luma);
    uint pattern = uint(L.shape.z) & 15u;
    if (pattern) att *= gobo(pattern, sP, L, time);
    float vis = 1;
    uint samples = min(uint(L.shape.w), 3u);
    if (isDyn) {
        if (att * (wrap + sPeak + rim) < .008) samples = 0;
        else if (att * (wrap + sPeak) < .04) samples = min(samples, 1u);
    } else {
        if (share < ShadowSkip * budget) samples = 0;
        else if (share < ShadowHard * budget) samples = min(samples, 1u);
    }
    if (samples) {
        float3 t1 = normalize(cross(dir, abs(dir.z) < .95 ? float3(0, 0, 1) : float3(1, 0, 0)));
        float3 t2 = cross(dir, t1);
        float rot = blueNoise(seed, time) * Tau, radius = samples > 1 ? L.shape.y * .82 : 0;
        // A fireball swallows whatever is blown up in it: only what stands outside it casts a shadow.
        float3 lamp = L.pos.xyz;
        if (isFlame(L)) {
            float ball = min(dist * .8, isBlast(L) ? 18. : 8.);
            lamp -= dir * ball;
            dist -= ball;
        }
        if (radius <= 0) {
            vis = shadowRay(sP, sN, lamp, self, occluders);
        } else {
            // Area light: Vogel disk with contact hardening (blockerT).
            float bt = blockerT(sP + sN * .35, dir, dist - .5, self, occluders);
            if (bt >= 0) radius *= lerp(.10, 1., saturate((bt - 2.) / 26.));
            float sr, cr;
            sincos(rot, sr, cr);
            float3 rt1 = (t1 * cr + t2 * sr) * radius;
            float3 rt2 = (t2 * cr - t1 * sr) * radius;
            float sum = bt < 0 ? 1 : 0;
            uint k = 0;
            for (; k + 1 < samples; ++k)
                sum += shadowRay(sP, sN, lamp + rt1 * diskUnit[k].x + rt2 * diskUnit[k].y, self, occluders);
            if (sum > 0 && sum < float(k + 1))
                for (; k < 8; ++k)
                    sum += shadowRay(sP, sN, lamp + rt1 * diskUnit[k].x + rt2 * diskUnit[k].y, self, occluders);
            vis = sum / float(k + 1);
        }
    }
    if (isDyn) {
        dynDiffuse += L.color.rgb * att * wrap * vis;
        dynSpec += L.color.rgb * att * (s + rim) * vis * (!isFlame(L) ? 1. : rimBackscatter ? .36 : .18);
    } else {
        diffuse += L.color.rgb * att * wrap * vis;
        spec += L.color.rgb * att * (s + rim) * vis;
    }
}
float occlusion(float3 P, float3 N, uint self, float2 seed, float time, float strength, uint occluders) {
    if (strength <= 0) return 1;
    float3 t1 = abs(N.z) > .5 ? float3(1, 0, 0) : float3(0, 0, 1);
    float3 t2 = cross(N, t1);
    float a = blueNoise(seed + 17.3, time + 3.0) * Tau, hit = 0;
    float sa, ca;
    sincos(a, sa, ca);
    static const float c120 = -0.5, s120 = 0.86602540;
    float2 cs[3] = {
        float2(ca, sa),
        float2(ca * c120 - sa * s120, sa * c120 + ca * s120),
        float2(ca * c120 + sa * s120, sa * c120 - ca * s120)
    };
    [unroll] for (uint k = 0; k < 3; ++k) {
        float3 d = normalize(N + (t1 * cs[k].x + t2 * cs[k].y) * .9);
        hit += 1 - visibility(P + N * .3, d, 28, self, occluders);
    }
    return 1 - strength * hit / 3 * .72;
}
void surfaceAt(float2 px, float4 f, out float3 P, out float3 N) {
    N = float3(0, 0, 1);
    P = float3(px, 0);
    bool spanX = px.x >= f.x - 30 && px.x <= f.x + f.z + 30;
    if (spanX && px.y < f.y && px.y >= f.y - 44) {
        P = float3(px.x, f.y + .6, f.y - px.y);
        N = float3(0, 1, 0);
        return;
    }
    if (spanX && px.y >= f.y + f.w)
        P = float3(px.x, px.y + 14, 14.4);
}
void roomSelect(float2 pixel, out uint first, out uint limit, out float lightTime, out uint occluders) {
    uint total = min(uint(world.z), MAX_LIGHTS);
    uint currentCount = total - uint(previousTone.z);
    bool departing = previousFloor.z > 0 &&
        all(pixel >= previousFloor.xy - float2(30, 44)) &&
        all(pixel < previousFloor.xy + previousFloor.zw + float2(30, 15));
    first = departing ? currentCount : 0;
    limit = departing ? total : currentCount;
    lightTime = departing ? previousTone.w : extent.w;
    occluders = departing ? 5 : 3;
}
float3 toneMatch(float2 px, float4 f, float3 N, float4 e, float4 bal) {
    bool inside = px.x >= f.x && px.x < f.x + f.z && px.y >= f.y && px.y < f.y + f.w;
    return (N.y > .5 ? e.y : inside ? e.x : e.z) * bal.rgb;
}
// Relaxed shadow toe: deeper, richer cast shadows and RTAO while keeping dark
// corners readable under linear HDR + filmic tone mapping.
float3 shadowToe(float3 e) { return e + .14 * max(.65 - e, 0); }
// Gentle HDR shoulder for wall fixtures right next to trim: keeps HDR headroom
// above 1.0 for bloom while preventing runaway clipping.
float3 trimShoulder(float3 e) {
    float3 over = max(e - 1.35, 0);
    return min(e, 1.35) + over / (1 + over / .65);
}
float3 keepChroma(float3 e, float k) {
    return lerp(dot(e, Luma).xxx, e, k);
}
// Swirling world-locked 3D studio mist density: turbulent wispy ribbons and
// height-stratified low-lying atmosphere (Neon/Toxic/Boss sets hug the lower air
// so bullets and enemies stay razor-crisp).
float volMedia(float3 P, float t, uint theme) {
    float2 w = P.xy + world.xy;
    float2 drift = float2(t * .022, -t * .014) + float2(P.z * .09, -P.z * .06);
    float2 warp = float2(vnoise(w * .018 + drift), vnoise(w * .018 + drift + float2(7.3, 13.1))) - .5;
    float wisps = vnoise((w + warp * 28.0) * .034 + drift * 1.4) * .65 +
                  vnoise((w - warp * 18.0) * .068 - drift * 1.1 + 19.7) * .35;
    // Height stratification: Neon (1), Toxic (3), Bosses (7..10) keep a subtle low-lying mist.
    bool mistyTheme = (theme == 1 || theme == 3 || theme >= 7);
    float lowLayer = mistyTheme ? exp(-P.z * .055) * .38 : 0.0;
    float base = lerp(.52, 1.38, smoothstep(.24, .78, wisps)) + lowLayer;
    return clamp(base, .15, 2.2);
}
// Volumetric in-scatter along the cabinet eye ray, focused on spotlights, doorway
// corridor shafts and high-energy blasts so swirling god rays break around actors.
float3 inscatter(float2 pixel) {
    uint first, limit, occluders;
    float time;
    roomSelect(pixel, first, limit, time, occluders);
    uint2 volMask = 0;
    uint count = min(limit - first, 64u);
    for (uint k = 0; k < count; ++k) {
        Light L = lights[first + k];
        bool isSpot = L.dir.w > -1;
        bool isDyn = isDynamicLight(L);
        float3 Q = L.pos.xyz - float3(pixel.x, pixel.y, 0);
        float zc = clamp(0.5 * (Q.y + Q.z), 0.0, fog.y);
        float3 dc = Q - float3(0, zc, zc);
        float minDist2 = dot(dc, dc);
        uint bit = 1u << (k & 31u);
        if (!isSpot && !isDyn && (L.pos.z > 42.0 || L.color.w < 0.35)) continue;
        if (isDyn && L.color.w < 0.14) continue;
        if (minDist2 < L.pos.w * L.pos.w) {
            if (k < 32u) volMask.x |= bit;
            else volMask.y |= bit;
        }
    }
    if ((volMask.x | volMask.y) == 0) return 0;
    uint theme = uint(round(first > 0 ? temporal.z : temporal.y));
    uint steps = uint(fog.z);
    float invSteps = 1.0 / float(steps);
    float jitter = blueNoise(floor(pixel) + world.xy + 41.7, time);
    float3 sumStatic = 0, sumDyn = 0;
    float weight = 0;
    float w = exp(-0.28 - 1.57 * (jitter * invSteps));
    float expStep = exp(-1.57 * invSteps);
    for (uint s = 0; s < steps; ++s) {
        float h = (float(s) + jitter) * invSteps;
        float z = h * fog.y;
        weight += w;
        float3 P = float3(pixel.x, pixel.y + z, z);
        float3 stepStatic = 0, stepDyn = 0;
        uint2 m = volMask;
        while (m.x != 0 || m.y != 0) {
            uint k;
            if (m.x != 0) { k = firstbitlow(m.x); m.x &= m.x - 1u; }
            else { k = 32u + firstbitlow(m.y); m.y &= m.y - 1u; }
            Light L = lights[first + k];
            bool isSpot = L.dir.w > -1;
            bool isDyn = isDynamicLight(L);
            float3 d = L.pos.xyz - P;
            float d2 = dot(d, d);
            if (d2 >= L.pos.w * L.pos.w) continue;
            float dist = max(sqrt(d2), .5);
            float x = dist / L.pos.w;
            if (x >= 1) continue;
            float x2 = x * x, win = saturate(1 - x2 * x2);
            float att = L.color.w * win * win / (1 + x2 * (isDyn ? 3.5 : 4.4));
            float3 dir = d / dist;
            if (isSpot) {
                float cone = smoothstep(L.dir.w, L.shape.x, dot(-dir, L.dir.xyz));
                // Doorway corridor spots (isDyn && isSpot) carve super-crisp volumetric wedges!
                att *= cone * cone * (isDyn ? 2.10 : 1.55);
            } else {
                att *= isFlame(L) ? 0.075 : isDyn ? 0.50 : 0.85;
            }
            if (att < .004) continue;
            uint pattern = uint(L.shape.z) & 15u;
            if (pattern) att *= gobo(pattern, P, L, time);
            const float g = isSpot ? .56 : .44;
            float c = dot(-dir, ViewDir);
            float denom = max(1 + g * g - 2 * g * c, 1e-3);
            float phase = (1 - g * g) / (denom * sqrt(denom));
            float lit = visibility(P, dir, dist - .5, NoSelf, occluders);
            float3 contrib = L.color.rgb * (att * phase * lit);
            if (isDyn) stepDyn += contrib;
            else stepStatic += contrib;
        }
        if (any(stepStatic + stepDyn > 0)) {
            float wm = w * volMedia(P, time, theme);
            sumStatic += stepStatic * wm;
            sumDyn += stepDyn * wm;
        }
        w *= expStep;
    }
    bool old = first > 0;
    float4 e = old ? previousExposure : exposure;
    return (sumStatic * e.x * (old ? previousBalance.rgb : balance.rgb) + sumDyn) / max(weight, 1e-3);
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint flags = uint(world.w);
    bool hiRes = (flags & 8) != 0;
    uint2 nativeSize = uint2(extent.xy);
    uint2 groundSize = hiRes ? nativeSize * 2 : nativeSize;
    uint specRowY = 512;
    uint spriteX = hiRes ? 1152 : 1024;
    uint spriteSpecY = hiRes ? 256 : 512;

    // 1) Ground/wall irradiance & specular (2x supersampled in hiRes mode).
    if (all(id.xy < groundSize)) {
        float2 pixel = hiRes ? (float2(id.xy) + .5) * .5 : float2(id.xy) + .5;
        float2 seed = float2(id.xy) + world.xy * (hiRes ? 2.0 : 1.0);
        uint total = min(uint(world.z), MAX_LIGHTS);
        uint currentCount = total - uint(previousTone.z);
        bool departing = previousFloor.z > 0 &&
            all(pixel >= previousFloor.xy - float2(30, 44)) &&
            all(pixel < previousFloor.xy + previousFloor.zw + float2(30, 15));
        uint first = departing ? currentCount : 0;
        uint limit = departing ? total : currentCount;
        float4 roomAmbient = departing ? previousAmbient : ambient;
        float2 roomTone = departing ? previousTone.xy : tone.xy;
        float lightTime = departing ? previousTone.w : extent.w;
        uint occluders = departing ? 5 : 3;
        bool specRows = (flags & 2) != 0;

        float3 P, N;
        float4 roomFloor = departing ? previousFloor : floorRect;
        surfaceAt(pixel, roomFloor, P, N);
        uint backgroundOccluders = occluders;
        if (pixel.y >= roomFloor.y && pixel.y < roomFloor.y + roomFloor.w &&
            (pixel.x < roomFloor.x || pixel.x >= roomFloor.x + roomFloor.z))
            backgroundOccluders = 1;
        if (roomFloor.z > 0 && pixel.x >= roomFloor.x - 30 && pixel.x < roomFloor.x + roomFloor.z + 30 &&
            pixel.y >= roomFloor.y + roomFloor.w && pixel.y < roomFloor.y + roomFloor.w + 15)
            backgroundOccluders &= ~1u;

        float ao = occlusion(P, N, NoSelf, seed, lightTime, roomTone.y, backgroundOccluders);
        float3 dynP, dynN;
        sideWallSurface(pixel, roomFloor, P, N, dynP, dynN);
        float3 diffuse = 0, spec = 0, dynDiffuse = 0, dynSpec = 0;
        // Convert room gloss into PBR roughness (polished resin ~0.30, matte jungle ~0.58).
        float floorRough = clamp(0.72 - roomAmbient.w * 0.48, 0.24, 0.68);
        uint2 groundMask;
        const float groundBudget = lightBudget(first, limit, P, N, all(P == dynP), groundMask);
        while (groundMask.x != 0 || groundMask.y != 0) {
            uint k;
            if (groundMask.x != 0) { k = firstbitlow(groundMask.x); groundMask.x &= groundMask.x - 1u; }
            else { k = 32u + firstbitlow(groundMask.y); groundMask.y &= groundMask.y - 1u; }
            shadeLight(first + k, P, N, dynP, dynN, NoSelf, roomAmbient.w, floorRough, float3(0.05, 0.05, 0.05), seed, lightTime,
                       backgroundOccluders, groundBudget, false, diffuse, spec, dynDiffuse, dynSpec);
        }

        float3 match = toneMatch(pixel, roomFloor, N, departing ? previousExposure : exposure,
                                 departing ? previousBalance : balance);
        float chroma = departing ? previousExposure.w : exposure.w;
        // Slightly deeper ambient contrast under HDR so shadows and spotlights pop.
        float3 staticGround = shadowToe(keepChroma((roomAmbient.rgb * 0.86 * ao + diffuse) * match, chroma));
        bool isWallOrMargin = N.y > .5 || pixel.x < roomFloor.x || pixel.x >= roomFloor.x + roomFloor.z ||
                              pixel.y < roomFloor.y || pixel.y >= roomFloor.y + roomFloor.w;
        if (isWallOrMargin)
            staticGround = trimShoulder(staticGround);
        // Dynamic fire/explosion light bypasses static room balance/chroma suppression
        // so orange fire and cyan plasma illuminate floors and walls in true color.
        float3 dynGround = dynDiffuse * (isWallOrMargin ? 0.68 : 0.60);
        float dynPeak = max(dynGround.r, max(dynGround.g, dynGround.b));
        // Beside a blast the floor is several times as bright as under the lamps; the tone map takes care of the rest.
        // The walls are pale metal: that much would burn them out to white.
        float2 shoulder = isWallOrMargin ? float2(0.35, 1.70) : float2(0.95, 0.09);
        if (dynPeak > shoulder.x) dynGround *= (shoulder.x + (dynPeak - shoulder.x) / (1.0 + (dynPeak - shoulder.x) * shoulder.y)) / dynPeak;
        float3 ground = staticGround + dynGround;
        lightMap[id.xy] = stabilise(id.xy, float4(ground, ao));
        if (specRows) {
            float4 specExposure = departing ? previousExposure : exposure;
            float3 staticSpec = trimShoulder(keepChroma(spec * specExposure.x * (departing ? previousBalance.rgb : balance.rgb), chroma));
            float3 sOut = staticSpec + dynSpec * 0.55;
            lightMap[id.xy + uint2(0, specRowY)] = stabilise(id.xy + uint2(0, specRowY), float4(sOut, 0));
        }
    }

    // 2) Native-res sprites & full native-res volumetric in-scatter.
    if (any(id.xy >= nativeSize)) return;
    float2 nPixel = float2(id.xy) + .5;
    if (fog.x > 0) {
        uint2 fogOrigin = hiRes ? uint2(1152, 512) : uint2(uint(fog.w), 0);
        if (hiRes) {
            float4 vol = float4(inscatter(nPixel), 1);
            lightMap[fogOrigin + id.xy] = stabilise(fogOrigin + id.xy, vol);
        } else {
            uint2 halfSize = uint2((nativeSize.x + 1) / 2, (nativeSize.y + 1) / 2);
            if (all(id.xy < halfSize))
                lightMap[fogOrigin + id.xy] = float4(inscatter(float2(id.xy) * 2 + 1), 1);
        }
    }

    uint total = min(uint(world.z), MAX_LIGHTS);
    uint currentCount = total - uint(previousTone.z);
    bool departing = previousFloor.z > 0 &&
        all(nPixel >= previousFloor.xy - float2(30, 44)) &&
        all(nPixel < previousFloor.xy + previousFloor.zw + float2(30, 15));
    uint first = departing ? currentCount : 0;
    uint limit = departing ? total : currentCount;
    float4 roomAmbient = departing ? previousAmbient : ambient;
    float2 roomTone = departing ? previousTone.xy : tone.xy;
    float lightTime = departing ? previousTone.w : extent.w;
    uint occluders = departing ? 5 : 3;
    bool specRows = (flags & 2) != 0;
    float chroma = departing ? previousExposure.w : exposure.w;
    float3 actorMatch = (departing ? previousExposure.x : exposure.x) *
                        (departing ? previousBalance.rgb : balance.rgb);
    float2 nSeed = floor(nPixel) + world.xy;

    float4 actorLight = 0;
    float3 actorSpec = 0, dynActorSpec = 0;
    if ((flags & 1) == 0 || spriteAt(int2(id.xy))) {
        uint a = NoSelf;
        float3 Pa = 0;
        uint centerOwner = (flags & 4) != 0 ? spriteOwner(int2(id.xy)) : 0u;
        if ((flags & 4) != 0 && tone.z > 0) {
            for (uint candidate = uint(tone.z) - 1; candidate < uint(tone.w); ++candidate) {
                float4 info = actors[candidate * 3 + 1], r = actors[candidate * 3 + 2];
                if (info.w > 0 && uint(info.x) == centerOwner &&
                    nPixel.x >= r.x - 8 && nPixel.x < r.x + r.y + 8 && nPixel.y >= r.z - r.w - 8 && nPixel.y < r.z + 8) {
                    a = candidate; break;
                }
            }
        }
        bool continuousSprite = (flags & 4) != 0 && centerOwner > 0;
        if (a == NoSelf && !continuousSprite) {
            RayDesc eye;
            eye.Origin = float3(nPixel.x, nPixel.y + 200, 200);
            eye.Direction = float3(0, -.70710678, -.70710678);
            eye.TMin = 0; eye.TMax = 420;
            RayQuery<RAY_FLAG_NONE> primary;
            primary.TraceRayInline(scene, RAY_FLAG_NONE, 1, eye);
            while (primary.Proceed()) {
                if (primary.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
                    float3 local = primary.CandidateObjectRayOrigin() +
                                   primary.CandidateObjectRayDirection() * primary.CandidateTriangleRayT();
                    if (silhouette(primary.CandidateInstanceID(), local)) primary.CommitNonOpaqueTriangleHit();
                }
            }
            if (primary.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
                a = primary.CommittedInstanceID();
                Pa = eye.Origin + eye.Direction * primary.CommittedRayT();
            }
        }
        if (a != NoSelf || continuousSprite) {
            float4 r = 0, info = float4(continuousSprite ? centerOwner : 0, 0, 0, 0);
            if (a != NoSelf) { r = actors[a * 3 + 2]; info = actors[a * 3 + 1]; }
            bool assembledBoss = info.w > 0;
            if (assembledBoss) Pa = float3(nPixel.x, r.z, r.z - nPixel.y);
            float u = saturate((nPixel.x - r.x) / max(r.y, 1.)), v = saturate((r.z - nPixel.y) / max(r.w, 1.));
            float th = (u - .5) * 2.5;
            float3 Na = normalize(float3(sin(th), cos(th) * .8, .3 + .5 * v));
            float3 spriteCol = float3(0.5, 0.5, 0.5);
            bool hasSpriteCol = (flags & 16) != 0;
            if (continuousSprite && !assembledBoss) {
                float localZ = spriteLocalZ(int2(id.xy), uint(info.x), (flags & 4) != 0);
                Pa = float3(nPixel.x, nPixel.y + localZ, localZ);
                Na = spriteReliefNormal(int2(id.xy), uint(info.x), (flags & 4) != 0, hasSpriteCol, spriteCol);
                a = SpriteSurface;
                // Dedicated retail-free turret palette banks (50,51,54,58 -> owner 51,52,55,59): matte, non-emissive so turrets stay crisp and never blow out.
                bool turretOwner = (info.x == 51. || info.x == 52. || info.x == 55. || info.x == 59.);
                info.y = turretOwner ? 2. : 0.;
            } else if (assembledBoss) {
                // Blend cylinder curvature with SDF/luminance relief so boss armor & limbs pop in 3D.
                float3 bev = spriteReliefNormal(int2(id.xy), uint(info.x), (flags & 4) != 0, hasSpriteCol, spriteCol);
                Na = normalize(lerp(Na, bev, 0.52));
            } else if (hasSpriteCol) {
                spriteCol = spriteRgb(int2(id.xy));
            }
            uint material = uint(round(info.y));
            bool isTurret = !assembledBoss && (info.x == 51. || info.x == 52. || info.x == 55. || info.x == 59. || material == 2);
            bool turretChrome = !assembledBoss && !isTurret && material == 3;
            bool bossFlesh = assembledBoss || material == 5;
            // Continuous semantic PBR material classification from displayed sprite
            // palette color (zero dependency on per-piece caster rectangles -> zero seams).
            float maxC = max(spriteCol.r, max(spriteCol.g, spriteCol.b));
            float minC = min(spriteCol.r, min(spriteCol.g, spriteCol.b));
            float sat = (maxC - minC) / max(maxC, 1e-3);
            float autoChrome = (hasSpriteCol && !isTurret) ? smoothstep(0.42, 0.72, maxC) * (1.0 - smoothstep(0.10, 0.24, sat)) : 0.0;
            float autoGold = (hasSpriteCol && !isTurret) ? smoothstep(0.55, 0.78, spriteCol.r) *
                                            smoothstep(0.36, 0.56, spriteCol.g) *
                                            (1.0 - smoothstep(0.18, 0.36, spriteCol.b)) *
                                            smoothstep(0.32, 0.52, spriteCol.r - spriteCol.b) : 0.0;
            float metallic = isTurret ? 0.0 : (turretChrome ? 0.68 : max(autoChrome * 0.78, autoGold * 0.72));
            bool polished = !isTurret && (turretChrome || metallic > 0.42);
            float3 diff = 0, dynDiff = 0;
            float baseGloss = isTurret ? 0.0 :
                              turretChrome ? .70 :
                              bossFlesh ? .74 : material == 4 ? .24 : .52;
            float gloss = isTurret ? 0.0 : lerp(baseGloss, 1.15, metallic);
            float baseRough = isTurret ? 0.90 :
                              turretChrome ? .34 :
                              bossFlesh ? .38 : material == 4 ? .64 : .44;
            float rough = isTurret ? 0.90 : lerp(baseRough, autoGold > autoChrome ? 0.26 : 0.24, metallic);
            float3 metalTint = autoGold > autoChrome ? float3(1.0, 0.78, 0.36) : max(spriteCol, float3(0.68, 0.72, 0.78));
            float3 f0 = lerp(bossFlesh ? float3(0.08, 0.08, 0.08) : float3(0.05, 0.05, 0.05), metalTint, metallic);
            uint2 actorMask;
            float3 shadeP = Pa + Na * .2;
            const float actorBudget = lightBudget(first, limit, shadeP, Na, true, actorMask);
            while (actorMask.x != 0 || actorMask.y != 0) {
                uint k;
                if (actorMask.x != 0) { k = firstbitlow(actorMask.x); actorMask.x &= actorMask.x - 1u; }
                else { k = 32u + firstbitlow(actorMask.y); actorMask.y &= actorMask.y - 1u; }
                shadeLight(first + k, shadeP, Na, shadeP, Na, a, gloss, rough, f0, nSeed, lightTime,
                           occluders, actorBudget, true, diff, actorSpec, dynDiff, dynActorSpec);
            }
            // Studio environment reflection sheen on metallic chrome/gold sprites.
            if (metallic > 0.15) {
                float3 R = reflect(-ViewDir, Na);
                float eb = saturate(R.z * 0.65 + 0.35);
                float envBand = eb * eb * eb;
                float er = 1.0 - saturate(dot(Na, ViewDir));
                float envRim = er * er * sqrt(er);
                actorSpec += (roomAmbient.rgb * 0.45 + float3(0.28, 0.32, 0.38)) * metalTint *
                             (envBand * 0.34 + envRim * 0.26) * metallic;
            }
            // Selective HDR self-emissive glow for vivid neon visors, laser/plasma cores & boss eyes
            // (skip turrets so their chassis and accent rings stay crisp rather than blooming white).
            float emissiveMask = (hasSpriteCol && !isTurret && !turretChrome) ? smoothstep(0.84, 0.96, maxC) * smoothstep(0.62, 0.85, sat) : 0.0;
            if (emissiveMask > 0.01) {
                dynActorSpec += spriteCol * spriteCol * emissiveMask * 0.24;
            }
            if (isTurret) {
                actorSpec = 0;
                dynActorSpec = 0;
            }
            float3 base = max(roomAmbient.rgb * 0.86, roomTone.x * 0.88);
            float3 staticActor = max(keepChroma((base + diff) * actorMatch, chroma), roomTone.x * 0.85);
            float3 dynActor = dynDiff * (isTurret ? 0.25 : 0.62);
            float dynActorPeak = max(dynActor.r, max(dynActor.g, dynActor.b));
            if (dynActorPeak > 0.90) dynActor *= (0.90 + (dynActorPeak - 0.90) / (1.0 + (dynActorPeak - 0.90) * 0.60)) / dynActorPeak;
            float most = 1e3;
            if (hasSpriteCol && !isTurret) {
                // Light paint has little left to gain, and the arcade's white hit flash nothing at all:
                // lit several times over it would bloom into a white veil over the fire.
                float3 paint = spriteCol * spriteCol;
                float bright = max(paint.r, max(paint.g, paint.b)), white = min(paint.r, min(paint.g, paint.b));
                float room = max(1.15 - bright * max(staticActor.r, max(staticActor.g, staticActor.b)), .04) / max(bright, .30);
                dynActorPeak = max(dynActor.r, max(dynActor.g, dynActor.b));
                dynActor *= room / sqrt(room * room + dynActorPeak * dynActorPeak);
                dynActorSpec *= 1 - smoothstep(.55, .95, white);
                most = .95 / max(bright, .30);   // paint times light stays below the bloom
            }
            float3 finalActor = staticActor + dynActor;
            if (isTurret) finalActor = min(finalActor, float3(0.92, 0.92, 0.92));
            finalActor = min(finalActor, most);
            actorLight = float4(finalActor,
                                (info.x + (polished ? 128 : 0)) / 255.);
        }
    }
    {
        uint2 at = id.xy + uint2(spriteX, 0);
        if (temporal.x > 0 && actorLight.a > 0) {
            float4 prev = lightMap[at];
            if (abs(prev.a - actorLight.a) < .002) {
                float3 d = abs(actorLight.rgb - prev.rgb);
                float k = temporal.x * (1 - smoothstep(.035, .24, max(d.r, max(d.g, d.b))));
                actorLight.rgb = lerp(actorLight.rgb, prev.rgb, k);
            }
        }
        lightMap[at] = actorLight;
    }
    if (specRows) lightMap[id.xy + uint2(spriteX, spriteSpecY)] = float4(keepChroma(actorSpec * actorMatch, chroma) + dynActorSpec * 0.55, 0);
}
