#include "skinning.h"

#include <cstring>

// This file is compiled with -ffp-contract=off (CMakeLists.txt). A fused multiply-add rounds once where the game's rounds twice.
#if defined(__FAST_MATH__)
#error "native skinning needs exact float arithmetic"
#endif

namespace skinning {
namespace {

using std::uint8_t, std::uint16_t, std::int16_t, std::int8_t, std::uint32_t;
typedef float Vec __attribute__((vector_size(16)));
typedef std::int32_t Mask __attribute__((vector_size(16)));

template <class T> T load(const uint8_t* p) {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

template <Type T> Vec stored(const uint8_t* p) {
    if constexpr (T == Type::byte) return Vec{float(load<int8_t>(p)), float(load<int8_t>(p + 1)), float(load<int8_t>(p + 2)), 0.0f};
    if constexpr (T == Type::half) return Vec{float(load<int16_t>(p)), float(load<int16_t>(p + 2)), float(load<int16_t>(p + 4)), 0.0f};
    return Vec{load<float>(p), load<float>(p + 4), load<float>(p + 8), 0.0f};
}

template <Type W> float weight(const uint8_t* p, int i) {
    if constexpr (W == Type::real) return load<float>(p + 4 * i);
    const uint16_t w = load<uint16_t>(p + 2 * i);
    return w ? float(w) / 65535.0f : 0.0f;
}

template <Type T, Type W> bool run(const Job& j) {
    // The game adds a normal's components to 0, so -0 becomes 0. It leaves floats as they are.
    const Vec bias = {j.bias[0], j.bias[1], j.bias[2], 0.0f};
    constexpr float kNormal = T == Type::byte ? 0x1.020408p-7f : 0x1.0002p-15f;  // 1/127 and 1/32767, as in the game
    // The fourth coordinate is set once. Each bone's matrix changes it for the next bone and even for the next vertex.
    float w = j.position ? 1.0f : 0.0f;
    Mask nan = {};
    for (uint32_t i = 0; i < j.count; i++) {
        const uint8_t* joints = j.joints.data + std::size_t(j.joints.stride) * i;
        const uint8_t* weights = j.weights.data + std::size_t(j.weights.stride) * i;
        Vec v = stored<T>(j.vertices.data + std::size_t(j.vertices.stride) * i);
        if (j.position) v = bias + v * j.scale;
        else if constexpr (T != Type::real) v = Vec{} + v * kNormal;
        Vec sum = {};
        for (int k = 0; k < j.bones; k++) {
            const float share = weight<W>(weights, k);
            if (share == 0.0f) break;
            if (joints[k] >= j.transform_count) return false;
            const uint8_t* m = j.transforms + joints[k] * kTransformSize + kTransformMatrix;
            Vec moved = load<Vec>(m + 16) * v[1];
            moved = moved + load<Vec>(m) * v[0];
            moved = moved + load<Vec>(m + 32) * v[2];
            moved = moved + load<Vec>(m + 48) * w;
            w = moved[3];
            sum = sum + moved * share;
        }
        nan |= sum != sum;
        const float result[3] = {sum[0], sum[1], sum[2]};
        std::memcpy(j.out + std::size_t(j.out_stride) * i, result, sizeof result);
    }
    return !(nan[0] | nan[1] | nan[2]);
}

template <Type T> bool run(const Job& j) {
    return j.weight_type == Type::real ? run<T, Type::real>(j) : run<T, Type::half>(j);
}

}  // namespace

bool skin(const Job& job) {
    switch (job.type) {
    case Type::byte: return run<Type::byte>(job);
    case Type::half: return run<Type::half>(job);
    default: return run<Type::real>(job);
    }
}

}  // namespace skinning
