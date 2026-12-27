// Native skinning against the same arithmetic done by ARM instructions in the JIT, bit for bit. The few instructions are
// written here; no game code or data is used.
#include "native_skinning.h"

#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "cpu.h"
#include "elf_loader.h"
#include "skinning.h"

namespace cpu {
std::string symbolize(u32) { return "synthetic"; }
}  // namespace cpu
static bool g_symbols = false;
namespace elf {
u32 find(const std::string& name) {
    if (!g_symbols) return 0;
    return mem::ELF_BASE + (name.find("Normals") != std::string::npos ? 0x3791cc : 0x378994);
}
}  // namespace elf

namespace {

void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

// ---- ARM: vldr/vstr Sd,[Rn,#4*word] and three-operand float instructions
u32 transfer(u32 op, int s, int rn, int word) { return op | u32(s & 1) << 22 | u32(rn) << 16 | u32(s >> 1) << 12 | u32(word); }
u32 vldr(int s, int rn, int word) { return transfer(0xed900a00, s, rn, word); }
u32 vstr(int s, int rn, int word) { return transfer(0xed800a00, s, rn, word); }
u32 math(u32 op, int d, int n, int m) {
    return op | u32(d & 1) << 22 | u32(n >> 1) << 16 | u32(d >> 1) << 12 | u32(n & 1) << 7 | u32(m & 1) << 5 | u32(m >> 1);
}
u32 vmul(int d, int n, int m) { return math(0xee200a00, d, n, m); }
u32 vmla(int d, int n, int m) { return math(0xee000a00, d, n, m); }
u32 vdiv(int d, int n, int m) { return math(0xee800a00, d, n, m); }
constexpr u32 kReturn = 0xe12fff1e;

constexpr u32 kCode = mem::ELF_BASE + 0x1000, kData = mem::ELF_BASE + 0x100000, kDataSize = 0x40000;
u32 g_code = kCode, g_bone = 0, g_scaled = 0, g_divide = 0;
u32 emit(const std::vector<u32>& words) {
    const u32 start = g_code;
    for (const u32 w : words) mem::w32(g_code, w), g_code += 4;
    return start;
}
void write_code() {
    std::vector<u32> c;
    // bone(matrix, vector[4], share, sum[3]): vector = matrix * vector; sum += share * vector
    for (int i = 0; i < 16; i++) c.push_back(vldr(i, 0, i));
    for (int i = 0; i < 4; i++) c.push_back(vldr(16 + i, 1, i));
    for (int r = 0; r < 4; r++) {
        c.push_back(vmul(20 + r, 17, 4 + r));
        c.push_back(vmla(20 + r, 16, r));
        c.push_back(vmla(20 + r, 18, 8 + r));
        c.push_back(vmla(20 + r, 19, 12 + r));
    }
    for (int r = 0; r < 4; r++) c.push_back(vstr(20 + r, 1, r));
    c.push_back(vldr(24, 2, 0));
    for (int r = 0; r < 3; r++) c.insert(c.end(), {vldr(25, 3, r), vmla(25, 24, 20 + r), vstr(25, 3, r)});
    c.push_back(kReturn);
    g_bone = emit(c);
    // scaled(out, base, scale, value): out = base + scale * value;  divide(out, a, b): out = a / b
    g_scaled = emit({vldr(0, 1, 0), vldr(1, 2, 0), vldr(2, 3, 0), vmla(0, 1, 2), vstr(0, 0, 0), kReturn});
    g_divide = emit({vldr(0, 1, 0), vldr(1, 2, 0), vdiv(2, 0, 1), vstr(2, 0, 0), kReturn});
}

// ---- guest data
u32 g_next = kData;
u32 room(u32 bytes) {
    const u32 at = g_next;
    g_next += (bytes + 31) & ~15u;
    require(g_next < kData + kDataSize, "test data fits");
    return at;
}
void putf(u32 at, float f) { mem::w32(at, std::bit_cast<u32>(f)); }
float getf(u32 at) { return std::bit_cast<float>(mem::r32(at)); }

std::mt19937 g_random(12345);
float real(float limit) { return std::uniform_real_distribution<float>(-limit, limit)(g_random); }
u32 number(u32 below) { return g_random() % below; }

struct Mesh {
    bool position = true;
    u32 type = 2, components = 3, weight_type = 4, bones = 2, count = 40, first = 0, gap = 0, out_stride = 3, bone_count = 20;
    u32 vertices = 0, joints = 0, weights = 0, scale = 0, transforms = 0, renderer = 0, range = 0, out = 0, scratch = 0;
};

u32 vertex_array(u32 components, u32 type, u32 stride, u32 vertices, u32 offset) {
    const u32 object = room(0x60), data = room((vertices * stride + components) * type + offset);
    mem::w32(object + 0x3c, vertices), mem::w32(object + 0x40, components), mem::w32(object + 0x44, type);
    mem::w32(object + 0x48, data), mem::w32(object + 0x50, offset), mem::w32(object + 0x58, stride);
    return object;
}
u32 element(u32 array, u32 vertex, u32 component) {
    const u32 size = mem::r32(array + 0x44);
    return mem::r32(array + 0x48) + mem::r32(array + 0x50) + (vertex * mem::r32(array + 0x58) + component) * size;
}

enum class Weights { usual, some_zero, none, one };

void fill(Mesh& m, Weights kind = Weights::usual) {
    g_next = kData;
    const u32 total = m.first + m.count;
    m.vertices = vertex_array(m.components, m.type, m.components + m.gap, total, 16);
    m.joints = vertex_array(m.bones, 1, m.bones + m.gap, total, 0);
    m.weights = vertex_array(m.bones, m.weight_type, m.bones + m.gap, total, 0);
    for (u32 v = 0; v < total; v++) {
        for (u32 c = 0; c < m.components; c++) {
            const u32 at = element(m.vertices, v, c);
            if (m.type == 1) *mem::host(at) = u8(number(256));
            else if (m.type == 2) mem::w16(at, u16(number(8) ? number(65536) : 0x8000));
            else putf(at, number(8) ? real(3.0f) : -0.0f);
        }
        for (u32 b = 0; b < m.bones; b++) {
            *mem::host(element(m.joints, v, b)) = u8(number(m.bone_count));
            bool zero = kind == Weights::none || (kind == Weights::one && b > 0) || (kind == Weights::some_zero && !number(3));
            if (m.weight_type == 2) mem::w16(element(m.weights, v, b), zero ? 0 : u16(1 + number(65535)));
            else putf(element(m.weights, v, b), zero ? (number(2) ? 0.0f : -0.0f) : real(1.0f));
        }
    }
    m.transforms = room(m.bone_count * skinning::kTransformSize);
    for (u32 b = 0; b < m.bone_count; b++)
        for (u32 i = 0; i < 16; i++)  // not an affine matrix: the fourth coordinate changes from bone to bone
            putf(m.transforms + b * skinning::kTransformSize + 8 + 4 * i, real(i % 4 == 3 ? 0.5f : 2.0f));
    m.scale = room(16);
    putf(m.scale, m.type == 2 ? 0.00031f : 1.7f);
    for (int i = 1; i < 4; i++) putf(m.scale + 4 * u32(i), real(5.0f));
    m.renderer = room(0x5a0), m.range = room(8), m.out = room(total * m.out_stride * 4), m.scratch = room(0x80);
    mem::w32(m.renderer + 0x59c, m.out), mem::w32(m.range, m.first), mem::w32(m.range + 4, m.count);
    for (u32 i = 0; i < total * m.out_stride; i++) mem::w32(m.out + 4 * i, 0xcdcdcdcd);
}

std::vector<u32> arguments(const Mesh& m) {
    const u32 s = m.scratch;
    if (m.position) return {m.renderer, m.out_stride, m.type, m.vertices, m.scale, m.joints, m.weights, s, s + 16, m.bones, m.weight_type, s + 32, s + 48, s + 64, m.transforms, m.range};
    return {m.renderer, m.out_stride, m.type, m.vertices, m.joints, m.weights, s, s + 16, m.bones, m.weight_type, s + 32, s + 48, s + 64, m.transforms, m.range};
}
const char* native(const Mesh& m) {
    const auto a = arguments(m);
    return m.position ? native_skinning::skin_positions(a.data()) : native_skinning::skin_normals(a.data());
}
std::vector<u32> output(const Mesh& m) {
    std::vector<u32> r;
    for (u32 i = 0; i < (m.first + m.count) * m.out_stride; i++) r.push_back(mem::r32(m.out + 4 * i));
    return r;
}

// The same with every rounding done by the ARM instructions
std::vector<u32> reference(const Mesh& m) {
    std::vector<u32> r((m.first + m.count) * m.out_stride, 0xcdcdcdcd);
    const u32 t = m.scratch;  // vector at 0, sum at 16, others from 32
    putf(t + 12, m.position ? 1.0f : 0.0f);
    for (u32 v = m.first; v < m.first + m.count; v++) {
        for (u32 c = 0; c < 3; c++) {
            const u32 at = element(m.vertices, v, c);
            const float stored = m.type == 1 ? float(std::int8_t(mem::r8(at))) : m.type == 2 ? float(std::int16_t(mem::r16(at))) : getf(at);
            putf(t + 40, stored);
            if (m.position) cpu::call(g_scaled, {t + 4 * c, m.scale + 4 + 4 * c, m.scale, t + 40});
            else if (m.type == 4) putf(t + 4 * c, stored);
            else {
                putf(t + 32, 0.0f), mem::w32(t + 36, m.type == 1 ? 0x3c010204 : 0x38000100);
                cpu::call(g_scaled, {t + 4 * c, t + 32, t + 36, t + 40});
            }
            putf(t + 16 + 4 * c, 0.0f);
        }
        const u32 position[3] = {mem::r32(t), mem::r32(t + 4), mem::r32(t + 8)};
        for (u32 b = 0; b < m.bones; b++) {
            const u32 at = element(m.weights, v, b);
            if (m.weight_type == 4) mem::w32(t + 44, mem::r32(at));
            else if (!mem::r16(at)) putf(t + 44, 0.0f);
            else {
                putf(t + 32, float(mem::r16(at))), putf(t + 36, 65535.0f);
                cpu::call(g_divide, {t + 44, t + 32, t + 36});
            }
            if (getf(t + 44) == 0.0f) break;
            for (u32 c = 0; c < 3; c++) mem::w32(t + 4 * c, position[c]);  // each bone moves the original; only the fourth stays
            cpu::call(g_bone, {m.transforms + mem::r8(element(m.joints, v, b)) * skinning::kTransformSize + 8, t, t + 44, t + 16});
        }
        for (u32 c = 0; c < 3; c++) r[v * m.out_stride + c] = mem::r32(t + 16 + 4 * c);
    }
    return r;
}

std::string name(const Mesh& m) {
    return std::string(m.position ? "positions" : "normals") + " type " + std::to_string(m.type) + " weights " + std::to_string(m.weight_type) + " bones " + std::to_string(m.bones);
}

void test_every_format() {
    int tested = 0;
    for (const bool position : {true, false})
        for (const u32 type : {1u, 2u, 4u})
            for (const u32 weight_type : {2u, 4u})
                for (const u32 bones : {1u, 2u, 3u, 4u})
                    for (const Weights kind : {Weights::usual, Weights::some_zero, Weights::none, Weights::one}) {
                        if (position && type == 1) continue;
                        Mesh m;
                        m.position = position, m.type = type, m.weight_type = weight_type, m.bones = bones;
                        m.components = 3 + tested % 2, m.gap = u32(tested % 3), m.first = u32(tested % 5) * 3, m.out_stride = 3 + u32(tested % 4);
                        fill(m, kind);
                        const char* why = native(m);
                        require(!why, name(m) + ": " + (why ? why : ""));
                        const auto got = output(m);
                        require(got == reference(m), name(m) + ": every bit is the same, and nothing else is written");
                        tested++;
                    }
    require(tested == 5 * 2 * 4 * 4, "all formats");
}

// Rounding once would give other results. That the test would notice is checked too.
void test_each_operation_is_rounded() {
    Mesh m;
    m.type = 4, m.bones = 1, m.count = 400;
    fill(m);
    require(!native(m), "skinned");
    require(output(m) == reference(m), "as on ARM");
    int fused_differs = 0;
    for (int i = 0; i < 1000; i++) {
        const u32 t = m.scratch;
        const float a = real(3), b = real(3), c = real(3);
        putf(t, 0), putf(t + 4, a), putf(t + 8, b), putf(t + 12, c);
        cpu::call(g_scaled, {t, t + 4, t + 8, t + 12});
        fused_differs += std::bit_cast<u32>(std::fma(b, c, a)) != mem::r32(t);
        volatile float product = b * c;
        require(std::bit_cast<u32>(a + product) == mem::r32(t), "VMLA rounds the product first");
    }
    require(fused_differs > 100, "a fused multiply-add would be noticed");
}

void test_tiny_and_huge_values() {
    for (const float size : {1e-39f, 1e-20f, 1e18f}) {  // denormals, results that become denormal, and overflow to infinity
        Mesh m;
        m.type = 4, m.bones = 3;
        fill(m);
        for (u32 v = 0; v < m.count; v++)
            for (u32 c = 0; c < 3; c++) putf(element(m.vertices, v, c), real(size));
        putf(m.scale, size > 1 ? 1e18f : 1.0f);
        for (u32 c = 1; c < 4; c++) putf(m.scale + 4 * c, 0.0f);
        const char* why = native(m);
        if (!why) require(output(m) == reference(m), "tiny and huge values");
        else require(size > 1, "only infinities can end in no number");
    }
}

void test_leaves_the_rest_to_the_game() {
    const Mesh usual = [] { Mesh m; fill(m); return m; }();
    require(!native(usual), "the usual mesh is skinned");
    const auto refused = [&](const std::string& what, auto change, bool untouched = true) {
        for (const bool position : {true, false}) {
            Mesh m;
            m.position = position;
            fill(m);
            change(m);
            require(native(m) != nullptr, what);
            if (untouched)
                for (u32 i = 0; i < m.count * 3; i++) require(mem::r32(m.out + 4 * i) == 0xcdcdcdcd, what + ": nothing written");
        }
    };
    refused("other vertex types", [](Mesh& m) { m.type = 5, mem::w32(m.vertices + 0x44, 5); });
    refused("fixed-point vertices", [](Mesh& m) { m.type = 3, mem::w32(m.vertices + 0x44, 3); });
    refused("a type that is not the array's", [](Mesh& m) { m.type = 4; });
    refused("two components", [](Mesh& m) { mem::w32(m.vertices + 0x40, 2); });
    refused("five components", [](Mesh& m) { mem::w32(m.vertices + 0x40, 5); });
    refused("byte weights", [](Mesh& m) { m.weight_type = 1, mem::w32(m.weights + 0x44, 1); });
    refused("other weight types", [](Mesh& m) { m.weight_type = 5, mem::w32(m.weights + 0x44, 5); });
    refused("fewer weights than bones", [](Mesh& m) { m.bones = 3, mem::w32(m.joints + 0x40, 3); });
    refused("fewer joints than bones", [](Mesh& m) { m.bones = 3, mem::w32(m.weights + 0x40, 3); });
    refused("joints that are not bytes", [](Mesh& m) { mem::w32(m.joints + 0x44, 2); });
    refused("no bones", [](Mesh& m) { m.bones = 0; });
    refused("five bones", [](Mesh& m) { m.bones = 5; });
    refused("a negative number of bones", [](Mesh& m) { m.bones = u32(-1); });
    refused("no stride", [](Mesh& m) { mem::w32(m.vertices + 0x58, 0); });
    refused("a negative stride", [](Mesh& m) { mem::w32(m.weights + 0x58, u32(-3)); });
    refused("an empty range", [](Mesh& m) { mem::w32(m.range + 4, 0); });
    refused("a negative range", [](Mesh& m) { mem::w32(m.range, u32(-1)); });
    refused("a huge range", [](Mesh& m) { mem::w32(m.range + 4, 0x7fffffff); });
    refused("an unmapped range", [](Mesh& m) { m.range = 0; });
    refused("no vertices", [](Mesh& m) { m.vertices = 0; });
    refused("unmapped vertex data", [](Mesh& m) { mem::w32(m.vertices + 0x48, 0xf0000000); });
    refused("vertices that go past the mapped memory", [](Mesh& m) { mem::w32(m.vertices + 0x48, kData + kDataSize - 0x40); });
    refused("unmapped bones", [](Mesh& m) { m.transforms = 0xf0000000; });
    refused("an unmapped output", [](Mesh& m) { mem::w32(m.renderer + 0x59c, 0xf0000000); });
    refused("an output over the vertices", [](Mesh& m) { mem::w32(m.renderer + 0x59c, element(m.vertices, 0, 0)); }, false);
    refused("an output over the bones", [](Mesh& m) { mem::w32(m.renderer + 0x59c, m.transforms); }, false);
    refused("vertices too close together in the output", [](Mesh& m) { m.out_stride = 2; });
    refused("a weight that is no number", [](Mesh& m) { putf(element(m.weights, 7, 0), NAN); }, false);
    refused("a matrix that is no number", [](Mesh& m) { for (u32 b = 0; b < m.bone_count; b++) putf(m.transforms + b * 0x48 + 8, INFINITY), putf(m.transforms + b * 0x48 + 24, -INFINITY); }, false);
    refused("a bone past the mapped memory", [](Mesh& m) {
        const u32 last = kData + kDataSize - 3 * skinning::kTransformSize;  // room for three
        for (u32 i = 0; i < 3 * skinning::kTransformSize; i += 4) mem::w32(last + i, mem::r32(m.transforms + i));
        m.transforms = last;
        for (u32 v = 0; v < m.count; v++) *mem::host(element(m.joints, v, 0)) = v == 30 ? 3 : 2, *mem::host(element(m.joints, v, 1)) = 0;
    }, false);
    // but one that no vertex uses, because its weight is 0, does not matter
    Mesh m;
    fill(m, Weights::one);
    for (u32 v = 0; v < m.count; v++) *mem::host(element(m.joints, v, 1)) = 255;
    const u32 last = kData + kDataSize - m.bone_count * skinning::kTransformSize;
    std::memcpy(mem::host(last), mem::host(m.transforms), m.bone_count * skinning::kTransformSize);
    m.transforms = last;
    require(!native(m) && output(m) == reference(m), "an unused bone is not looked at");
}

void test_other_libraries_are_left_alone() {
    require(!native_skinning::install(), "no symbols");
    g_symbols = true;
    const u32 at = mem::ELF_BASE + 0x378994;
    mem::commit(at & ~0xfffu, 0x3000);
    mem::w32(at, 0xe92d4ff0);
    require(!native_skinning::install() && mem::r32(at) == 0xe92d4ff0, "other code");
    native_skinning::set_enabled(false);
    require(!native_skinning::install() && mem::r32(at) == 0xe92d4ff0, "--no-native-skinning");
}

}  // namespace

int main() {
    try {
        require(mem::init() && cpu::init(), "guest");
        mem::commit(kCode, 0x1000);
        mem::commit(kData, kDataSize);
        write_code();
        test_every_format();
        test_each_operation_is_rounded();
        test_tiny_and_huge_values();
        test_leaves_the_rest_to_the_game();
        test_other_libraries_are_left_alone();
        std::cout << "Native skinning tests passed: bit for bit as with ARM instructions\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
