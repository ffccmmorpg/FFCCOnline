// The bodies of characters and monsters: bending the skin along the bones (CChara::CMesh::skin) and the turn of a bone
// (CMath::SRTToMatrixRT). Both give exactly the numbers of the game's own code, which handles one coordinate at a time.
// They come from separate multiplications and additions, so this file is built without joining them (see CMakeLists.txt).
#if defined(RECOMP_PROJECT_FFCC)
#include "../gx/gx_internal.h"
#include "abi_bridge.h"
#include "hle_stubs.h"
#include "isa/big_endian.h"
#include "memory.h"

#include <bit>
#include <cmath>
#include <cstring>

#if defined(__x86_64__)
#include <immintrin.h>

extern "C" {
void func_8006EFE8(CpuContext*);                        // CChara::CMesh::skin
void func_8001BFE0(CpuContext*);                        // CMath::SRTToMatrixRT
}

namespace {
uint32_t Load32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return __builtin_bswap32(v); }
uint16_t Load16(const uint8_t* p) { uint16_t v; std::memcpy(&v, p, 2); return __builtin_bswap16(v); }
float LoadFloat(const uint8_t* p) { return std::bit_cast<float>(Load32(p)); }
void StoreFloat(uint8_t* p, float f) { const uint32_t v = __builtin_bswap32(std::bit_cast<uint32_t>(f)); std::memcpy(p, &v, 4); }

struct Bone { __m128 x, y, z, at; };                    // the columns of its matrix

// Three whole numbers of 16 bits and how far they are scaled, as the game set it up for the kind (position, normal).
struct Kind {
    __m128 in, out;
    bool good;
    explicit Kind(uint32_t setup) {
        const auto scale = [](uint32_t s) { return std::ldexp(1.0f, int(s ^ 32u) - 32); };
        in = _mm_set1_ps(1.0f / scale(setup >> 24 & 63)); out = _mm_set1_ps(scale(setup >> 8 & 63));
        good = (setup & 0x00070007u) == 0x00070007u;
    }
    __m128 load(const uint8_t* p) const {
        uint32_t xy; uint16_t z;
        std::memcpy(&xy, p, 4); std::memcpy(&z, p + 4, 2);
        const __m128i raw = _mm_insert_epi16(_mm_cvtsi32_si128(int(xy)), z, 2);
        const __m128i high = _mm_shuffle_epi8(raw, _mm_setr_epi8(-1, -1, 1, 0, -1, -1, 3, 2, -1, -1, 5, 4, -1, -1, -1, -1));
        return (_mm_cvtepi32_ps(_mm_srai_epi32(high, 16)) * in);
    }
    void store(uint8_t* p, __m128 v) const {
        const __m128 held = _mm_min_ps(_mm_set1_ps(32767.0f), _mm_max_ps(_mm_set1_ps(-32768.0f), (v * out)));
        const __m128i packed = _mm_shuffle_epi8(_mm_cvttps_epi32(held), _mm_setr_epi8(1, 0, 5, 4, 9, 8, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1));
        const uint32_t xy = uint32_t(_mm_cvtsi128_si32(packed)); const uint16_t z = uint16_t(_mm_extract_epi16(packed, 2));
        std::memcpy(p, &xy, 4); std::memcpy(p + 4, &z, 2);
    }
};

__m128 Turned(const Bone& b, __m128 v) {
    const __m128 xy = ((b.x * _mm_shuffle_ps(v, v, 0x00)) + (b.y * _mm_shuffle_ps(v, v, 0x55)));
    return _mm_fmadd_ps(b.z, _mm_shuffle_ps(v, v, 0xAA), xy);
}
__m128 Placed(const Bone& b, __m128 v) {
    return (_mm_fmadd_ps(b.z, _mm_shuffle_ps(v, v, 0xAA), (b.x * _mm_shuffle_ps(v, v, 0x00))) + (b.at + (b.y * _mm_shuffle_ps(v, v, 0x55))));
}

class Bones {
    const uint8_t* skins_;
    int last_ = -1;
    Bone bone_{};
public:
    explicit Bones(const uint8_t* skins) : skins_(skins) {}
    const Bone& operator[](int i) {
        if (i == last_) return bone_;
        last_ = i;
        const __m256i swap = _mm256_broadcastsi128_si256(_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
        const uint8_t* const at = skins_ + size_t(i) * 0x64;
        const __m256i two = _mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(at)), swap);
        __m128 a = _mm_castsi128_ps(_mm256_castsi256_si128(two)), b = _mm_castsi128_ps(_mm256_extracti128_si256(two, 1));
        __m128 c = _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(at + 32)), _mm256_castsi256_si128(swap)));
        __m128 d = _mm_setzero_ps();
        _MM_TRANSPOSE4_PS(a, b, c, d);
        return bone_ = {a, b, c, d};
    }
};
} // namespace

extern "C" void skin_8006efe8(CpuContext* ctx) {
    const uint32_t* const r = ctx->gpr;
    const auto stacked = [&](uint32_t at) { return Memory::Read32(r[1] + at); };
    const Kind places(ctx->gqr[5]), normals(ctx->gqr[6]);
    if (!places.good || !normals.good || (r[5] | r[6]) != 0) return func_8006EFE8(ctx);   // points that hang on several bones: not seen
    const auto host = [](uint32_t at) { return static_cast<uint8_t*>(GuestToHostPtr(at, 1)); };
    const uint8_t* const from = host(stacked(8)); uint8_t* const to = host(stacked(12));
    const uint8_t* const normalFrom = host(stacked(16)); uint8_t* const normalTo = host(stacked(20));
    Bones bones(host(r[7]));

    const uint8_t* p = host(r[8]);
    for (int left = int(r[4]); left > 0;) {
        const Bone& bone = bones[Load16(p)];
        const uint32_t place = Load16(p + 2) * 6u;
        const int count = Load16(p + 4);
        places.store(to + place, Placed(bone, places.load(from + place)));
        p += 6;
        for (int i = 0; i < count; ++i, p += 2) {
            const uint32_t n = Load16(p) * 6u;
            normals.store(normalTo + n, Turned(bone, normals.load(normalFrom + n)));
        }
        left -= 6 + 2 * count;
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8006EFE8, skin_8006efe8, "skin_8006efe8");

extern "C" void bone_turn_8001bfe0(CpuContext* ctx) {
    uint8_t* const m = static_cast<uint8_t*>(GuestToHostPtr(ctx->gpr[4], 48));
    const uint8_t* const pose = static_cast<const uint8_t*>(GuestToHostPtr(ctx->gpr[5], 24));
    if (m == nullptr || pose == nullptr) return func_8001BFE0(ctx);
    const double x = LoadFloat(pose + 12), y = LoadFloat(pose + 16), z = LoadFloat(pose + 20);
    const float sx = float(std::sin(x)), cx = float(std::cos(x)), sy = float(std::sin(y)), cy = float(std::cos(y));
    const float sz = float(std::sin(z)), cz = float(std::cos(z));
    const float sxsy = sx * sy, cxsy = cx * sy;
    const float cxsz = cx * sz, cxcz = cx * cz, sxsz = sx * sz, sxcz = sx * cz;
    StoreFloat(m, cy * cz);                       StoreFloat(m + 16, cy * sz);                      StoreFloat(m + 32, -sy);
    StoreFloat(m + 4, std::fma(cz, sxsy, -cxsz)); StoreFloat(m + 20, std::fma(sz, sxsy, cxcz));     StoreFloat(m + 36, sx * cy);
    StoreFloat(m + 8, std::fma(cz, cxsy, sxsz));  StoreFloat(m + 24, std::fma(sz, cxsy, -sxcz));    StoreFloat(m + 40, cx * cy);
    std::memcpy(m + 12, pose, 4); std::memcpy(m + 28, pose + 4, 4); std::memcpy(m + 44, pose + 8, 4);
}
REGISTER_NATIVE_FUNCTION_AS(0x8001BFE0, bone_turn_8001bfe0, "bone_turn_8001bfe0");
#endif
#endif
