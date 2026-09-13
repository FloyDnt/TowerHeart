#include "tables.hpp"

// Materials and the picture records they point at. A material stores texture
// slots and plain numbers; which id is which depends on the shader class in
// the first byte of the flag, so only the slots with one meaning across the
// whole family are named here.

namespace th::lab::tables {
namespace {

constexpr FieldEntry kMaterial[] = {
    {"1", "payload", FieldType::Empty, "Always empty: a material keeps no payload.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref,
     "Diffuse texture, the only slot that means the same in every shader class; 30 materials leave it empty.",
     Confidence::Fact},
    {"42", "normalMap", FieldType::Ref,
     "Normal map in the shader classes 15, 18, 36, 38 and 54; a number in 22, 27 "
     "and 42.",
     Confidence::Fact},
    {"43", "reflectionMap", FieldType::Ref, "Reflection map, cube maps included; a number in the shader class 22.",
     Confidence::Fact},
    {"44", "specularMask", FieldType::Ref, "Mask of the specular highlight; a number in the shader class 22.",
     Confidence::Fact},
    {"49", "specularColorMap", FieldType::Ref, "Colour map of the specular highlight.", Confidence::Fact},
    {"50", "normalMapAlternate", FieldType::Ref,
     "Normal map in the shader classes 10, 18 and 42; a number in 36, 38, 50 and 55.", Confidence::Fact},
};

constexpr FieldEntry kTexture[] = {
    {"1", "payload", FieldType::List, "Payload of the record: its own chain of mip levels, with no file header.",
     Confidence::Fact, true},
    {"1/20", "levels", FieldType::Records, "The mip level records, the largest first.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]TX\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the texture, usually the file it came from.", Confidence::Fact,
     true},
};

constexpr FieldEntry kCubeMap[] = {
    {"1", "payload", FieldType::List, "Payload of the record: six full mip chains, one face after another.",
     Confidence::Fact, true},
    {"1/20", "levels", FieldType::Records, "The mip level records of all six faces in a row.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]TX\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the reflection map.", Confidence::Fact, true},
};

constexpr FieldEntry kMipLevel[] = {
    {"20", "width", FieldType::Int32, "Width of the level in pixels.", Confidence::Fact, true},
    {"21", "height", FieldType::Int32, "Height of the level in pixels.", Confidence::Fact, true},
    {"22", "pixels", FieldType::Bytes, "The pixels, each row padded to eight bytes.", Confidence::Fact, true},
    {"23", "format", FieldType::Int32, "Pixel format: 3 RGB 24 bit, 5 BGRA 32 bit, 7 DXT1, 9 DXT3, 11 DXT5.",
     Confidence::Fact, true},
};

constexpr FieldEntry kIcon[] = {
    {"1", "payload", FieldType::List, "Payload of the record: the pixels, without mip levels.", Confidence::Fact, true},
    {"1/30", "pixels", FieldType::Bytes, "Raw BGRA pixels, four bytes each, rows padded to eight bytes.",
     Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]IMG\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name, the picture the icon was imported from.", Confidence::Fact, true},
    {"32", "width", FieldType::Int32, "Width in pixels; not a power of two on most pictures.", Confidence::Fact, true},
    {"33", "height", FieldType::Int32, "Height in pixels.", Confidence::Fact, true},
};

constexpr FieldEntry kInterfaceImage[] = {
    {"1", "payload", FieldType::List, "Payload of the record: the pixels, without mip levels.", Confidence::Fact, true},
    {"1/30", "pixels", FieldType::Bytes, "Raw RGB565 pixels, two bytes each, rows padded to eight bytes.",
     Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]IMG\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name, the picture the image was imported from.", Confidence::Fact, true},
    {"32", "width", FieldType::Int32, "Width in pixels.", Confidence::Fact, true},
    {"33", "height", FieldType::Int32, "Height in pixels.", Confidence::Fact, true},
};

constexpr FieldEntry kKeyedImage[] = {
    {"1", "payload", FieldType::List, "Payload of the record: the pixels, without mip levels.", Confidence::Fact, true},
    {"1/30", "pixels", FieldType::Bytes, "Raw RGB565 pixels, two bytes each, rows padded to eight bytes.",
     Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]IMG\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name, the picture the image was imported from.", Confidence::Fact, true},
    {"32", "width", FieldType::Int32, "Width in pixels.", Confidence::Fact, true},
    {"33", "height", FieldType::Int32, "Height in pixels.", Confidence::Fact, true},
    {"40", "colorKey", FieldType::Int32,
     "Colour that stands for transparent, in the same RGB565 as the pixels; 0xF800 on 27 records.",
     Confidence::Hypothesis},
    {"43", "widthCopy", FieldType::Int32, "Copy of the width; equal to field 32 on all 35 records.", Confidence::Fact,
     true},
    {"44", "heightCopy", FieldType::Int32, "Copy of the height; equal to field 33 on all 35 records.", Confidence::Fact,
     true},
};

constexpr ClassSchema kClasses[] = {
    {"material", ClassFlag(ClassFlag::kAny, 6, 65, 0), true, Scope::Pack,
     "Texture slots and numbers of one shader class; the first flag byte is the shader class.", kMaterial},
    {"texture", ClassFlag(61, 0, 65, 0), true, Scope::Pack, "A texture: its own chain of mip levels.", kTexture},
    {"cubeMap", ClassFlag(153, 0, 65, 0), true, Scope::Pack, "A reflection map: six faces of mip levels in a row.",
     kCubeMap},
    {"mipLevel", ClassFlag(36, 0, 65, 0), true, Scope::Pack, "One level of a mip chain.", kMipLevel, "texture",
     "1/20/1/*"},
    {"icon", ClassFlag(152, 0, 65, 0), true, Scope::Pack, "An interface icon: raw BGRA pixels of any size.", kIcon},
    {"interfaceImage", ClassFlag(118, 0, 65, 0), true, Scope::Pack, "An interface picture: raw RGB565 pixels.",
     kInterfaceImage},
    {"keyedInterfaceImage", ClassFlag(119, 0, 65, 0), true, Scope::Pack,
     "An interface picture with a colour key and a second copy of its size.", kKeyedImage},
};

} // namespace

std::span<const ClassSchema> materials()
{
    return kClasses;
}

} // namespace th::lab::tables
