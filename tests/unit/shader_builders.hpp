#pragma once

// Shader byte code built by hand: a constant table the way the compiler lays
// it out and a shader model 2 token stream around it.

#include <th/core/byte_writer.hpp>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace th::test::shaders {

/// One constant of a synthetic table.
struct ConstantSpec
{
    std::string name;
    u16 registerSet = 2;
    u16 registerIndex = 0;
    u16 registerCount = 1;
    u16 parameterClass = 1; // vector
    u16 type = 3;           // float
    u16 rows = 1;
    u16 columns = 4;
    u16 elements = 1;
    std::vector<std::pair<std::string, ConstantSpec>> members;
    std::vector<f32> defaults;
};

/// Lays a constant table out the way the compiler does: the header, the
/// constant records, then the type records, strings and default values in
/// whatever order, since every reference is an offset.
class TableBuilder
{
public:
    Bytes build(const std::vector<ConstantSpec>& constants, std::string_view target, u32 version)
    {
        m_out = ByteWriter();
        // header: size, creator, version, count, info offset, flags, target
        m_out.u32v(28);
        const u64 creatorAt = m_out.size();
        m_out.u32v(0);
        m_out.u32v(version);
        m_out.u32v(static_cast<u32>(constants.size()));
        m_out.u32v(28);
        m_out.u32v(0x108);
        const u64 targetAt = m_out.size();
        m_out.u32v(0);
        // the constant records, with holes for the offsets filled in below
        std::vector<u64> nameAt;
        std::vector<u64> typeAt;
        std::vector<u64> defaultAt;
        for (const ConstantSpec& constant : constants) {
            nameAt.push_back(m_out.size());
            m_out.u32v(0);
            m_out.u16v(constant.registerSet);
            m_out.u16v(constant.registerIndex);
            m_out.u16v(constant.registerCount);
            m_out.u16v(2);
            typeAt.push_back(m_out.size());
            m_out.u32v(0);
            defaultAt.push_back(m_out.size());
            m_out.u32v(0);
        }
        for (size_t i = 0; i < constants.size(); ++i) {
            m_out.patchU32(nameAt[i], writeString(constants[i].name));
            m_out.patchU32(typeAt[i], writeType(constants[i]));
            if (!constants[i].defaults.empty()) {
                m_out.patchU32(defaultAt[i], static_cast<u32>(m_out.size()));
                for (const f32 value : constants[i].defaults) {
                    m_out.f32v(value);
                }
            }
        }
        m_out.patchU32(creatorAt, writeString("Synthetic compiler"));
        m_out.patchU32(targetAt, writeString(target));
        return m_out.take();
    }

private:
    u32 writeString(std::string_view text)
    {
        const u32 at = static_cast<u32>(m_out.size());
        m_out.bytes(text.data(), text.size());
        m_out.u8v(0);
        while (m_out.size() % 4 != 0) {
            m_out.u8v(0xAB);
        }
        return at;
    }

    u32 writeType(const ConstantSpec& spec)
    {
        // members first, so the record can point at them
        std::vector<std::pair<u32, u32>> memberRefs;
        for (const auto& [name, member] : spec.members) {
            memberRefs.emplace_back(writeString(name), writeType(member));
        }
        u32 memberInfo = 0;
        if (!memberRefs.empty()) {
            memberInfo = static_cast<u32>(m_out.size());
            for (const auto& [name, type] : memberRefs) {
                m_out.u32v(name);
                m_out.u32v(type);
            }
        }
        const u32 at = static_cast<u32>(m_out.size());
        m_out.u16v(spec.parameterClass);
        m_out.u16v(spec.type);
        m_out.u16v(spec.rows);
        m_out.u16v(spec.columns);
        m_out.u16v(spec.elements);
        m_out.u16v(static_cast<u16>(spec.members.size()));
        m_out.u32v(memberInfo);
        return at;
    }

    ByteWriter m_out;
};

/// A shader model 2 token stream: version, the table as a comment, a few
/// declarations and instructions, the end token.
inline Bytes tokenStream(bool vertex, const Bytes& table, bool withEnd = true)
{
    ByteWriter w;
    w.u32v(vertex ? 0xFFFE0200u : 0xFFFF0200u);
    Bytes comment = {'C', 'T', 'A', 'B'};
    comment.insert(comment.end(), table.begin(), table.end());
    while (comment.size() % 4 != 0) {
        comment.push_back(0);
    }
    w.u32v(0xFFFEu | (static_cast<u32>(comment.size() / 4) << 16));
    w.bytes(comment);
    // a register token: type bits at 28 and 11, the index in the low bits
    const auto reg = [](u32 type, u32 index) {
        return 0x80000000u | ((type & 7u) << 28) | (((type >> 3) & 3u) << 11) | index;
    };
    if (vertex) {
        // dcl_position v0, dcl_normal v1, dcl_texcoord1 v2, dcl_blendweight v3
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u | 0);
        w.u32v(reg(1, 0));
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u | 3);
        w.u32v(reg(1, 1));
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u | 5 | (1u << 16));
        w.u32v(reg(1, 2));
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u | 1);
        w.u32v(reg(1, 3));
        // def c0, 1, 0, 0, 0 - not an instruction
        w.u32v(81u | (5u << 24));
        w.u32v(reg(2, 0));
        w.f32v(1);
        w.f32v(0);
        w.f32v(0);
        w.f32v(0);
        // mov oPos, v0 ; mul r0, v1, c0
        w.u32v(1u | (2u << 24));
        w.u32v(reg(4, 0));
        w.u32v(reg(1, 0));
        w.u32v(5u | (3u << 24));
        w.u32v(reg(0, 0));
        w.u32v(reg(1, 1));
        w.u32v(reg(2, 0));
    } else {
        // dcl_2d s0, dcl_cube s1, dcl t0
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u | (2u << 27));
        w.u32v(reg(10, 0));
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u | (3u << 27));
        w.u32v(reg(10, 1));
        w.u32v(31u | (2u << 24));
        w.u32v(0x80000000u);
        w.u32v(reg(3, 0));
        // texld r0, t0, s0 ; texld r1, t0, s1 ; mul oC0, r0, r1
        w.u32v(66u | (3u << 24));
        w.u32v(reg(0, 0));
        w.u32v(reg(3, 0));
        w.u32v(reg(10, 0));
        w.u32v(66u | (3u << 24));
        w.u32v(reg(0, 1));
        w.u32v(reg(3, 0));
        w.u32v(reg(10, 1));
        w.u32v(5u | (3u << 24));
        w.u32v(reg(8, 0));
        w.u32v(reg(0, 0));
        w.u32v(reg(0, 1));
    }
    if (withEnd) {
        w.u32v(0x0000FFFFu);
    }
    return w.take();
}

inline std::vector<ConstantSpec> vertexConstants()
{
    ConstantSpec camera;
    camera.name = "CameraPos";
    camera.registerIndex = 13;
    camera.columns = 3;
    ConstantSpec matrix;
    matrix.name = "VPM";
    matrix.registerIndex = 9;
    matrix.registerCount = 4;
    matrix.parameterClass = 2;
    matrix.rows = 4;
    matrix.columns = 4;
    ConstantSpec color;
    color.name = "Color";
    ConstantSpec pos;
    pos.name = "Pos";
    pos.columns = 3;
    ConstantSpec lights;
    lights.name = "PL";
    lights.registerIndex = 21;
    lights.registerCount = 15;
    lights.parameterClass = 5;
    lights.type = 0;
    lights.rows = 1;
    lights.columns = 7;
    lights.elements = 5;
    lights.members = {{"Color", color}, {"Pos", pos}};
    ConstantSpec fade;
    fade.name = "Fade";
    fade.registerIndex = 30;
    fade.defaults = {0.5f, 1.0f, 0.0f, 2.0f};
    return {camera, fade, lights, matrix};
}

inline std::vector<ConstantSpec> pixelConstants()
{
    ConstantSpec diffuse;
    diffuse.name = "DiffuseS";
    diffuse.registerSet = 3;
    diffuse.registerIndex = 0;
    diffuse.parameterClass = 4;
    diffuse.type = 12;
    diffuse.rows = 1;
    diffuse.columns = 1;
    ConstantSpec reflection = diffuse;
    reflection.name = "ReflectionMapS";
    reflection.registerIndex = 1;
    reflection.type = 14;
    ConstantSpec settings;
    settings.name = "LocalSettings";
    settings.registerIndex = 11;
    return {diffuse, settings, reflection};
}

} // namespace th::test::shaders
