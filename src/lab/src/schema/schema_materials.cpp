#include "tables.hpp"

// Materials, the picture records they point at, and the shader programs that
// draw them. A material stores texture slots and plain numbers; which id is
// which depends on the shader class in the first byte of the flag, so the
// family below names only what holds across every class and one table per
// class names the rest.

namespace th::lab::tables {
namespace {

constexpr FieldEntry kMaterial[] = {
    {"1", "payload", FieldType::Empty, "Always empty: a material keeps no payload.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref,
     "Colour map, the only slot that means the same in every shader class; 30 Fill materials leave it empty.",
     Confidence::Fact},
    {"40", "blendMode", FieldType::Byte,
     "0 opaque, 1 alpha blend scaled by field 41, 6 the mode of light beams and fire, 0x7f alpha test; absent on "
     "852 records, which draw opaque. On Metal, Relief and Overlord the tested alpha is the red channel of the mask.",
     Confidence::Fact},
};

constexpr FieldEntry kDefaultVL[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Colour map, sampled by the DefaultVL programs as baseTex.", Confidence::Fact,
     true},
    {"31", "depthWriteMode", FieldType::Int32,
     "Zero whenever present, on 12 records, mostly the ones of mode 6; named after the one editor property left.",
     Confidence::Hypothesis},
    {"40", "blendMode", FieldType::Byte, "0 opaque (420), 1 blend (124), 6 effect (25), 0x7f alpha test (152).",
     Confidence::Fact, true},
    {"41", "blendValue", FieldType::Float32, "Alpha multiplier, 0.05 to 0.92 on 13 blended records.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kDefaultPPL[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Colour map, DiffuseS of the DefaultPPL programs.", Confidence::Fact, true},
    {"31", "depthWriteMode", FieldType::Int32, "Zero whenever present, on 14 records.", Confidence::Hypothesis},
    {"40", "blendMode", FieldType::Byte, "0 opaque (381), 1 blend (14), 6 effect (12), 0x7f alpha test (57).",
     Confidence::Fact, true},
    {"41", "blendValue", FieldType::Float32, "Alpha multiplier on 4 blended records.", Confidence::Hypothesis},
    {"50", "normalMap", FieldType::Ref,
     "Normal map, NormalMapS: x in the alpha channel, y in the green one, z rebuilt by the program.", Confidence::Fact,
     true},
};

constexpr FieldEntry kReflectiveVL[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Colour map; its alpha scales the reflection in the ReflectiveVL program.",
     Confidence::Fact, true},
    {"40", "blendMode", FieldType::Byte, "0x7f alpha test on 22 records; absent on the other 100.", Confidence::Fact},
    {"42", "reflectionMap", FieldType::Ref, "Cube map of the reflection maps namespace, ReflectionMapS.",
     Confidence::Fact, true},
    {"43", "reflectionMask", FieldType::Ref,
     "Plane picture scaling the reflection, ReflectionMaskS of the ReflectiveVLEx program; empty on 96 records.",
     Confidence::Fact, true},
};

constexpr FieldEntry kReflectivePPL[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Colour map, DiffuseS.", Confidence::Fact, true},
    {"42", "reflectionMap", FieldType::Ref, "Cube map of the reflection maps namespace, ReflectionMapS.",
     Confidence::Fact, true},
    {"43", "reflectionMask", FieldType::Ref, "Plane picture scaling the reflection, ReflectionMaskS.", Confidence::Fact,
     true},
    {"50", "normalMap", FieldType::Ref, "Normal map, NormalMapS, x in alpha and y in green.", Confidence::Fact, true},
    {"51", "fresnelMin", FieldType::Float32,
     "Reflection at a straight view, the x of the FresnelMinMax constant; 0.0, 0.3 or 0.7 on 20 records.",
     Confidence::Hypothesis},
    {"52", "fresnelMax", FieldType::Float32,
     "Reflection at a grazing view, the y of FresnelMinMax; -1.0 to 1.2 on 36 records.", Confidence::Hypothesis},
};

constexpr FieldEntry kFill[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref,
     "The one byte empty list on 30 records; the 5 that name a picture use its alpha as the mask of FillMasked.",
     Confidence::Fact, true},
    {"31", "depthWriteMode", FieldType::Int32, "Zero on the one record that carries it.", Confidence::Hypothesis},
    {"40", "blendMode", FieldType::Byte, "0 opaque (30), 1 blend (1), 6 effect (4).", Confidence::Fact, true},
    {"41", "blendValue", FieldType::Float32, "Alpha of the fill, 0.6 or 3.0 on 5 records.", Confidence::Hypothesis},
    {"42", "fillColorRed", FieldType::Float32,
     "Red of the FillColor constant; 0.0 on the black materials, absent where the colour stays white.",
     Confidence::Fact},
    {"43", "fillColorGreen", FieldType::Float32, "Green of the FillColor constant.", Confidence::Fact},
    {"44", "fillColorBlue", FieldType::Float32, "Blue of the FillColor constant.", Confidence::Fact},
};

constexpr FieldEntry kWindVL[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Colour map of the swaying foliage.", Confidence::Fact, true},
    {"40", "blendMode", FieldType::Byte, "0x7f alpha test on 53 records, 1 blend on 3.", Confidence::Fact, true},
    {"42", "windFrequency", FieldType::Float32,
     "1.0 on the 5 records that state it; Frequency is one of the two numbers of the Wind types.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kUnlit[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Colour map drawn as it is by the Default program.", Confidence::Fact, true},
    {"31", "depthWriteMode", FieldType::Int32, "Zero on the 2 records that carry it.", Confidence::Hypothesis},
    {"40", "blendMode", FieldType::Byte, "0 opaque (19), 1 blend (3), 6 effect (2), 0x7f alpha test (4).",
     Confidence::Fact, true},
    {"41", "blendValue", FieldType::Float32, "0.5 on the 2 records of mode 6.", Confidence::Hypothesis},
};

constexpr FieldEntry kMetal[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Colour map, DiffuseS; its alpha is not read.", Confidence::Fact, true},
    {"40", "blendMode", FieldType::Byte,
     "0x7f alpha test (197) or 1 blend (27) on the red channel of the mask; absent on 680 records.", Confidence::Fact},
    {"41", "blendValue", FieldType::Float32, "50.0 on the one record that carries it.", Confidence::Hypothesis},
    {"42", "normalMap", FieldType::Ref, "Normal map, NormalMapS, x in alpha and y in green.", Confidence::Fact, true},
    {"43", "reflectionMap", FieldType::Ref,
     "Cube map of the reflection maps namespace, ReflectionMapS; empty on 20 records.", Confidence::Fact, true},
    {"44", "mask", FieldType::Ref,
     "MaskS: red is the alpha the program writes, green scales the highlight, blue scales the reflection.",
     Confidence::Fact, true},
    {"45", "fresnelMin", FieldType::Float32,
     "Reflection at a straight view, the y of LocalSettings; 0.1 to 5 on 480 records, below field 52 on 287 of "
     "320 pairs.",
     Confidence::Hypothesis},
    {"46", "specularStrength", FieldType::Float32,
     "Multiplier of highlight, reflection and normal map, the w of LocalSettings; 1.0 on 518 of 882 records.",
     Confidence::Hypothesis},
    {"47", "specularPower", FieldType::Float32,
     "Exponent of the highlight, the x of LocalSettings the program raises to; 0.1 to 100, 8.0 on 463 of 904.",
     Confidence::Fact, true},
    {"49", "specularColorMap", FieldType::Ref, "Colour of the highlight, SpecularMapS.", Confidence::Fact, true},
    {"50", "fadeStart", FieldType::Float32,
     "30 to 800, always equal to field 51 on the 229 records that carry both; the pair the editor calls Material "
     "Fade Start and Range.",
     Confidence::Hypothesis},
    {"51", "fadeRange", FieldType::Float32, "The second number of the fade pair, equal to field 50 on every record.",
     Confidence::Hypothesis},
    {"52", "fresnelMax", FieldType::Float32,
     "Reflection at a grazing view, the z of LocalSettings; 0.2 to 10 on 438 records.", Confidence::Hypothesis},
};

constexpr FieldEntry kRelief[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Colour map, DiffuseS, sampled at the relief offset.", Confidence::Fact, true},
    {"40", "blendMode", FieldType::Byte, "0 opaque (392), 1 blend (13), 0x7f alpha test (16) on the mask red.",
     Confidence::Fact, true},
    {"42", "normalMap", FieldType::Ref, "Normal map, NormalMapS, x in alpha and y in green; empty on 4 records.",
     Confidence::Fact, true},
    {"43", "reflectionMap", FieldType::Empty, "The one byte empty list on all 421 records: Relief reflects nothing.",
     Confidence::Fact, true},
    {"44", "mask", FieldType::Ref,
     "MaskS: red is the alpha the program writes, green scales the highlight, blue is the height the relief offset "
     "reads.",
     Confidence::Fact, true},
    {"45", "reliefStrength", FieldType::Float32,
     "0.2 to 2, 1.0 on 210 of 372 records; the scale of the relief offset, the y of the C10 constant.",
     Confidence::Hypothesis},
    {"47", "specularPower", FieldType::Float32,
     "Exponent of the highlight, the x of C10; 0.5 to 64, 8.0 on 284 of 421.", Confidence::Fact, true},
    {"49", "specularColorMap", FieldType::Ref, "Colour of the highlight, SpecularMapS; empty on 5 records.",
     Confidence::Fact, true},
    {"50", "fadeStart", FieldType::Float32, "30 to 400, equal to field 51 on all 191 records that carry both.",
     Confidence::Hypothesis},
    {"51", "fadeRange", FieldType::Float32, "The second number of the fade pair.", Confidence::Hypothesis},
};

constexpr FieldEntry kTree[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Leaf card colour map, DiffuseTX.", Confidence::Fact, true},
    {"40", "blendMode", FieldType::Byte, "0x7f alpha test on all 57 records.", Confidence::Fact, true},
    {"52", "shadeStrength", FieldType::Float32,
     "0.0 to 0.8, 0.7 on 30 of 53 records; how much the crown darkens its far side, the w of ShadeParamA.",
     Confidence::Hypothesis},
    {"53", "shadeStrengthVariation", FieldType::Float32,
     "0.2 to 1.0 on 17 records; the per vertex variation of the shade, the ShadeParamB constant.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kWindPPL[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Colour map of the swaying trunk or branch.", Confidence::Fact, true},
    {"40", "blendMode", FieldType::Byte, "0x7f alpha test (33) or 0 opaque (12).", Confidence::Fact, true},
    {"42", "windFrequency", FieldType::Float32, "1.0 on the 11 records that state it.", Confidence::Hypothesis},
    {"50", "normalMap", FieldType::Ref, "Normal map, NormalMapS, x in alpha and y in green.", Confidence::Fact, true},
    {"51", "bumpWeight", FieldType::Float32,
     "1.0 or 1.5 on all 45 records; the number only the per pixel Wind type carries.", Confidence::Hypothesis, true},
};

constexpr FieldEntry kLava[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Colour map, DiffuseS, sampled at the warped coordinates.", Confidence::Fact,
     true},
    {"31", "depthWriteMode", FieldType::Int32, "Zero on the 13 records that carry it.", Confidence::Hypothesis},
    {"40", "blendMode", FieldType::Byte, "6 effect (13), 0 opaque (8), 1 blend (2).", Confidence::Fact, true},
    {"41", "blendValue", FieldType::Float32, "0.5 to 0.7 on 6 records.", Confidence::Hypothesis},
    {"52", "distortionAmplitude", FieldType::Float32,
     "0.01 to 0.1 on all 23 records; the x of DistortionSettings, the size of the warp in texture space.",
     Confidence::Hypothesis, true},
    {"53", "distortionFrequency", FieldType::Float32,
     "0.2 to 15 on all 23 records; the y of DistortionSettings, the wave number over the world position.",
     Confidence::Hypothesis, true},
    {"54", "distortionSpeed", FieldType::Float32, "0.3 to 8 on all 23 records; the pace of the warp.",
     Confidence::Hypothesis, true},
};

constexpr FieldEntry kWaterfall[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Colour map scrolled along v.", Confidence::Fact, true},
    {"31", "depthWriteMode", FieldType::Int32, "Zero on the 6 records that carry it.", Confidence::Hypothesis},
    {"40", "blendMode", FieldType::Byte, "1 blend (16) or 6 effect (4).", Confidence::Fact, true},
    {"41", "blendValue", FieldType::Float32, "0.9 on 14 of 18 records.", Confidence::Hypothesis},
    {"50", "scrollSpeed", FieldType::Float32,
     "-1.2 to 0.5 on 19 records, mostly negative; the v offset per second of the ScrollSettings constant.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kOverlord[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]MAT\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the material.", Confidence::Fact, true},
    {"30", "diffuseMap", FieldType::Ref, "Colour map of the armour, DiffuseS.", Confidence::Fact, true},
    {"42", "normalMap", FieldType::Ref, "Normal map, NormalMapS, x in alpha and y in green.", Confidence::Fact, true},
    {"43", "reflectionMap", FieldType::Ref, "The armour cube map of the reflection maps namespace, ReflectionMapS.",
     Confidence::Fact, true},
    {"44", "mask", FieldType::Ref, "MaskS: green scales the highlight, blue the reflection.", Confidence::Fact, true},
    {"45", "fresnelMin", FieldType::Float32, "0.1 or 0.3 on 16 records; the y of LocalSettings.",
     Confidence::Hypothesis},
    {"46", "specularStrength", FieldType::Float32, "1.0 to 2.0 on all 24 records.", Confidence::Hypothesis, true},
    {"47", "specularPower", FieldType::Float32, "8.0 or 16.0 on all 24 records; the exponent of the highlight.",
     Confidence::Fact, true},
    {"52", "fresnelMax", FieldType::Float32, "0.5 to 2.0 on 18 records; the z of LocalSettings.",
     Confidence::Hypothesis},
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

// The programs share one layout: two blobs with their sizes stated twice.
constexpr FieldEntry kProgram[] = {
    {"1", "payload", FieldType::List, "The two builds of the program with their sizes.", Confidence::Fact, true},
    {"1/60", "payloadByteCodeSize", FieldType::Int32, "Length of the byte code blob, equal to field 61.",
     Confidence::Fact, true},
    {"1/61", "byteCode", FieldType::Bytes,
     "DirectX 9 token stream, vs_2_0 or ps_2_0, with the CTAB constant table the compiler left in it.",
     Confidence::Fact, true},
    {"1/65", "payloadConsoleSize", FieldType::Int32, "Length of the console blob, equal to field 66.", Confidence::Fact,
     true},
    {"1/66", "consoleBuild", FieldType::Bytes,
     "Big-endian build of the same program for the console release: magic 0x102A1101 (vertex) or 0x102A1100 "
     "(pixel), two part sizes adding up to the blob, the same constant names, target vs_3_0 / ps_3_0.",
     Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [SHADERS]VS\\index or [TERRAINSHADERS]PS\\index.",
     Confidence::Fact, true},
    {"21", "name", FieldType::String, "Name of the program, Metal or DefaultPPL_W2_PL4.", Confidence::Fact, true},
    {"61", "byteCodeSize", FieldType::Int32, "Length of the byte code blob.", Confidence::Fact, true},
    {"62", "sourcePath", FieldType::String, "Path of the source, VS\\Metal.fva or PS\\Metal.fpa.", Confidence::Fact,
     true},
    {"66", "consoleSize", FieldType::Int32, "Length of the console blob.", Confidence::Fact, true},
    {"67", "sourcePathCopy", FieldType::String, "The same path as field 62 on all 145 records.", Confidence::Fact,
     true},
};

constexpr FieldEntry kInclude[] = {
    {"1", "payload", FieldType::Empty, "Always empty.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [SHADERS]IS\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "VSTypes, VSProc, PSTypes or PSProc.", Confidence::Fact, true},
    {"50", "text", FieldType::String, "The HLSL include text: structs, functions and defines the programs share.",
     Confidence::Fact, true},
};

constexpr ClassSchema kClasses[] = {
    {"material", ClassFlag(ClassFlag::kAny, 6, 65, 0), true, Scope::Pack,
     "Texture slots and numbers of one shader class; the first flag byte is the shader class, and the table of that "
     "class names the rest.",
     kMaterial},
    {"materialDefaultVL", ClassFlag(8, 6, 65, 0), true, Scope::Pack,
     "Default Vertex Lighting: a colour map lit per vertex by the DefaultVL programs.", kDefaultVL},
    {"materialDefaultPPL", ClassFlag(10, 6, 65, 0), true, Scope::Pack,
     "Default Per Pixel Lighting: a colour and a normal map, the DefaultPPL programs.", kDefaultPPL},
    {"materialReflectiveVL", ClassFlag(15, 6, 65, 0), true, Scope::Pack,
     "Reflective Vertex Lighting: a colour map and a cube reflection with its mask, the ReflectiveVL programs.",
     kReflectiveVL},
    {"materialReflectivePPL", ClassFlag(18, 6, 65, 0), true, Scope::Pack,
     "Reflective Per Pixel Lighting: the reflection with a normal map and a fresnel pair, the ReflectivePPL programs.",
     kReflectivePPL},
    {"materialFill", ClassFlag(22, 6, 65, 0), true, Scope::Pack,
     "Fill: one flat colour, the Fill pixel program, whose whole body is a mov of the FillColor constant to the "
     "target - no map and no light.",
     kFill},
    {"materialWindVL", ClassFlag(27, 6, 65, 0), true, Scope::Pack,
     "Wind Vertex Lighting: foliage swayed by the WindVL programs and drawn by the DefaultVL pixel program.", kWindVL},
    {"materialUnlit", ClassFlag(32, 6, 65, 0), true, Scope::Pack,
     "The colour map as it is, the Default programs: their constant tables are fed neither Ambient nor the DL "
     "array every lit family carries, so the class is drawn without light. The type name of the editor is not "
     "settled between Default and Glow, though the Glow type has colour numbers of its own that no record here "
     "carries.",
     kUnlit},
    {"materialMetal", ClassFlag(36, 6, 65, 0), true, Scope::Pack,
     "Metal: normal map, cube reflection, mask and specular colour map, the Metal programs.", kMetal},
    {"materialRelief", ClassFlag(38, 6, 65, 0), true, Scope::Pack,
     "Relief: the Metal set with a height in the mask instead of a reflection, the Relief programs.", kRelief},
    {"materialTree", ClassFlag(40, 6, 65, 0), true, Scope::Pack,
     "Tree: leaf cards shaded by the crown and swayed by the wind, the Tree programs.", kTree},
    {"materialWindPPL", ClassFlag(42, 6, 65, 0), true, Scope::Pack,
     "Wind Per Pixel Lighting: swayed by the WindPPL programs, lit through a normal map by DefaultPPL.", kWindPPL},
    {"materialLava", ClassFlag(48, 6, 65, 0), true, Scope::Pack,
     "Lava: a colour map warped by the distortion of the Lava programs.", kLava},
    {"materialWaterfall", ClassFlag(50, 6, 65, 0), true, Scope::Pack,
     "Waterfall: a colour map scrolled along v by the Waterfall programs.", kWaterfall},
    {"materialOverlord", ClassFlag(54, 6, 65, 0), true, Scope::Pack,
     "Overlord: the armour of the player, a metal with its own two lights, the Overlord programs.", kOverlord},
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
    {"vertexShader", ClassFlag(2, 0, 65, 0), true, Scope::Pack,
     "A vertex program of the system pack: the DirectX 9 byte code and the console build of it.", kProgram},
    {"pixelShader", ClassFlag(3, 0, 65, 0), true, Scope::Pack,
     "A pixel program of the system pack: the DirectX 9 byte code and the console build of it.", kProgram},
    {"shaderInclude", ClassFlag(187, 0, 65, 0), true, Scope::Pack, "An HLSL include text the programs were built with.",
     kInclude},
};

} // namespace

std::span<const ClassSchema> materials()
{
    return kClasses;
}

} // namespace th::lab::tables
