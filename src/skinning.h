// Moves the vertices or normals of a character along with its bones, exactly as the game's ARM code does: the same operations
// in the same order, each rounded on its own (VMLA rounds the product and then the sum). Knows nothing about the guest.
#pragma once

#include <cstdint>

namespace skinning {

enum class Type { byte = 1, half = 2, real = 4 };  // int8, int16 and float, by the game's numbers

struct Array {
    const std::uint8_t* data = nullptr;  // of the first vertex
    std::uint32_t stride = 0;            // bytes from one vertex to the next
};

struct Job {
    bool position = true;  // or a normal
    Type type = Type::half, weight_type = Type::real;
    Array vertices, joints, weights;
    int bones = 0;                       // per vertex at most, 1 to 4; a weight of 0 ends the list earlier
    float scale = 1.0f, bias[3] = {};    // positions only: bias + scale * stored
    const std::uint8_t* transforms = nullptr;
    std::uint32_t transform_count = 0;   // that can be read
    std::uint8_t* out = nullptr;         // three floats for each vertex
    std::uint32_t out_stride = 0;
    std::uint32_t count = 0;
};

inline constexpr std::uint32_t kTransformSize = 0x48, kTransformMatrix = 8;  // m3g::Transform; the matrix is stored by columns

// False if it met something that only the original code gets exactly right: a NaN, or a bone outside transform_count. What is
// in `out` is of no use then.
bool skin(const Job& job);

}  // namespace skinning
