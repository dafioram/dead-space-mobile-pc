#include "native_skinning.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

#include "cpu.h"
#include "elf_loader.h"
#include "log.h"
#include "skinning.h"

#if defined(__x86_64__) || defined(__i386__)
#include <xmmintrin.h>
#endif

namespace native_skinning {
namespace {

bool g_enabled = true;

// OpenGLES11Renderer::processVertexBufferPositionsSoftwareSkinnedRange, ...NormalsSoftwareSkinnedRange and all they call
constexpr u32 kPositions = 0x378994, kNormals = 0x3791cc;
constexpr struct {
    u32 offset, size;
    u64 hash;  // FNV-1a
} kCode[] = {
    {kPositions, 1456, 0x152907415a2bb60f}, {kNormals, 1740, 0x7634751d30a8e410},
    {0x37641c, 296, 0xe53abc24631b5096},  // applySkinWeights<3>
    {0x36d198, 192, 0xede8224ecb58fc39},  // VertexArray::get(int, int, signed char*)
    {0x36d258, 204, 0xf1e8a24e9077115e},  // VertexArray::get(int, int, short*)
    {0x36d610, 896, 0x429550228e48ab3c},  // VertexArray::get(int, int, float*)
    {0x36b548, 56, 0xad135398fdfc706e},   // Transform::transform(float*, int)
    {0x32c0a4, 164, 0x39da44d000a110ca},  // Matrix4::transform(Vector4&)
};

struct Range {
    u32 begin = 0, end = 0;
    bool overlaps(const Range& o) const { return begin < o.end && o.begin < end; }
};

// `count` pieces of `size` bytes, `stride` apart; false if any of it is not mapped
bool span(u32 begin, u64 stride, u32 count, u32 size, Range& out) {
    const u64 length = stride * (count - 1) + size;
    if (length > 0x7fffffff || !mem::range_mapped(begin, u32(length))) return false;
    out = {begin, u32(begin + length)};
    return true;
}

// m3g::VertexArray: +0x40 components, +0x44 type, +0x48 data, +0x50 offset in it, +0x58 elements from one vertex to the next
struct VertexArray {
    int components = 0, type = 0;
    skinning::Array array;
    Range memory;
};
const char* read(u32 object, u32 first, u32 count, VertexArray& out) {
    if (!mem::range_mapped(object, 0x5c)) return "a vertex array is not mapped";
    out.components = int(mem::r32(object + 0x40)), out.type = int(mem::r32(object + 0x44));
    const u32 elements = mem::r32(object + 0x58);
    if (out.type != 1 && out.type != 2 && out.type != 4) return "unknown vertex format";
    if (out.components < 1 || out.components > 4 || elements < 1 || elements > 256) return "unknown vertex layout";
    const u32 size = u32(out.type), stride = elements * size;  // (a type is as large as its number)
    const u64 begin = u64(mem::r32(object + 0x48) + mem::r32(object + 0x50)) + u64(first) * stride;
    // the game reads two components even where there is one
    if (begin > 0xffffffff || !span(u32(begin), stride, count, size * u32(out.components == 1 ? 2 : out.components), out.memory))
        return "vertex data is not mapped";
    out.array = {mem::host(u32(begin)), stride};
    return nullptr;
}

struct Call {
    u32 renderer, out_stride, type, vertices, scale_and_bias, joints, weights, bones, weight_type, transforms, range;
    u32 scratch[4];  // the caller's; it never reads them
};

const char* run(const Call& c, bool position) {
    if (!mem::range_mapped(c.renderer + 0x59c, 4) || !mem::range_mapped(c.range, 8)) return "an argument is not mapped";
    const u32 first = mem::r32(c.range), count = mem::r32(c.range + 4);
    if (count < 1 || count > 0x100000 || first > 0x100000) return "unusual range";
    if (c.out_stride < 3 || c.out_stride > 256) return "unusual output layout";
    if (c.bones < 1 || c.bones > 4) return "unusual number of bones";
    VertexArray vertices, joints, weights;
    if (const char* why = read(c.vertices, first, count, vertices)) return why;
    if (const char* why = read(c.joints, first, count, joints)) return why;
    if (const char* why = read(c.weights, first, count, weights)) return why;
    // Where an array has too few components the game goes on with what is left in the caller's buffers
    if (vertices.type != int(c.type) || (position && c.type == 1) || vertices.components < 3) return "unknown vertex format";
    if (joints.type != 1 || int(c.bones) > joints.components) return "unknown bone format";
    if (weights.type != int(c.weight_type) || weights.type == 1 || int(c.bones) > weights.components) return "unknown weight format";

    skinning::Job job;
    job.position = position;
    job.type = skinning::Type(c.type), job.weight_type = skinning::Type(c.weight_type);
    job.vertices = vertices.array, job.joints = joints.array, job.weights = weights.array;
    job.bones = int(c.bones), job.count = count, job.out_stride = c.out_stride * 4;
    Range scale, transforms, out;
    if (position) {
        if (!span(c.scale_and_bias, 0, 1, 16, scale)) return "an argument is not mapped";
        std::memcpy(&job.scale, mem::host(c.scale_and_bias), 4);
        std::memcpy(job.bias, mem::host(c.scale_and_bias + 4), 12);
    }
    if (!span(c.transforms, 0, 1, skinning::kTransformSize, transforms)) return "bones are not mapped";
    u64 mapped = (u64(c.transforms) & ~u64(mem::PAGE_SIZE - 1)) + mem::PAGE_SIZE;
    while (mapped < u64(c.transforms) + 256 * skinning::kTransformSize && mapped < 0xffff0000 && mem::is_mapped(u32(mapped))) mapped += mem::PAGE_SIZE;
    job.transforms = mem::host(c.transforms);
    const u64 begin = u64(mem::r32(c.renderer + 0x59c)) + u64(first) * job.out_stride;
    if (begin > 0xffffffff || !span(u32(begin), job.out_stride, count, 12, out)) return "the output is not mapped";
    // Bones past the end of the mapped memory, or in the output, are refused if a vertex really asks for them
    if (out.begin > c.transforms) mapped = std::min<u64>(mapped, out.begin);
    job.transform_count = u32((mapped - c.transforms) / skinning::kTransformSize);
    // Reading its own output would make the order matter, and the game's code could not start over
    for (const Range& r : {vertices.memory, joints.memory, weights.memory, scale, transforms})
        if (out.overlaps(r)) return "the output overlaps the input";
    for (const u32 s : c.scratch)
        if (out.overlaps({s, s + 16})) return "the output overlaps the input";
    job.out = mem::host(u32(begin));
    return skinning::skin(job) ? nullptr : "a value is not a number, or a bone is not mapped";
}

// Rounding to nearest, and no flushing of tiny numbers to 0, on both sides
bool plain_floats(cpu::Ctx& c) {
    if (c.fpscr() & 0x07f70000) return false;  // AHP, DN, FZ, RMode, Stride, Len
#if defined(__x86_64__) || defined(__i386__)
    return !(_mm_getcsr() & 0xe040);  // FTZ, rounding, DAZ
#elif defined(__aarch64__)
    u64 fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    return !(fpcr & 0x03c00003);  // DN, FZ, RMode, AH, FIZ
#else
    return false;
#endif
}

template <int N, const char* (*Skin)(const u32*)> void entered(cpu::Ctx& c) {
    const char* why = "unusual float mode";
    if (plain_floats(c)) {
        u32 arguments[N];
        for (int i = 0; i < N; i++) arguments[i] = c.arg(i);
        why = Skin(arguments);
    }
    if (!why) return cpu::skip_function(c, 0);
    static std::atomic<int> logged{0};  // the game's own function runs now
    if (logged < 20 && logged++ < 20) LOGW("native skinning: left to the game's code: %s", why);
}

}  // namespace

const char* skin_positions(const u32* a) {
    return run({a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[9], a[10], a[14], a[15], {a[7], a[8], a[12], a[13]}}, true);
}

const char* skin_normals(const u32* a) {
    return run({a[0], a[1], a[2], a[3], 0, a[4], a[5], a[8], a[9], a[13], a[14], {a[6], a[7], a[11], a[12]}}, false);
}

void set_enabled(bool on) { g_enabled = on; }

bool install() {
    if (!g_enabled) {
        LOGI("native skinning: off (--no-native-skinning)");
        return false;
    }
    if (elf::find("_ZNK3m3g18OpenGLES11Renderer48processVertexBufferPositionsSoftwareSkinnedRangeEiiPKNS_11VertexArrayEPKfS3_S3_PaPfiiS7_S7_S7_PKNS_9TransformERKNS_11IndexBuffer10IndexRangeE") != mem::ELF_BASE + kPositions ||
        elf::find("_ZNK3m3g18OpenGLES11Renderer46processVertexBufferNormalsSoftwareSkinnedRangeEiiPKNS_11VertexArrayES3_S3_PaPfiiS5_S5_S5_PKNS_9TransformERKNS_11IndexBuffer10IndexRangeE") != mem::ELF_BASE + kNormals) {
        LOGW("native skinning: unsupported library; the game's own code is used");
        return false;
    }
    for (const auto& f : kCode) {
        u64 hash = 0xcbf29ce484222325;
        if (mem::range_mapped(mem::ELF_BASE + f.offset, f.size))
            for (u32 i = 0; i < f.size; i++) hash = (hash ^ mem::r8(mem::ELF_BASE + f.offset + i)) * 0x100000001b3;
        if (hash != f.hash) {
            LOGW("native skinning: unsupported code at +%x; the game's own code is used", f.offset);
            return false;
        }
    }
    if (!cpu::hook_entry(mem::ELF_BASE + kPositions, "skin positions", entered<kPositionArguments, skin_positions>) ||
        !cpu::hook_entry(mem::ELF_BASE + kNormals, "skin normals", entered<kNormalArguments, skin_normals>)) {
        LOGW("native skinning: could not be installed; the game's own code is used");
        return false;
    }
    LOGI("native skinning: on");
    return true;
}

}  // namespace native_skinning
