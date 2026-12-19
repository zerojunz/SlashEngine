#pragma once

#include "slash/core/result.hpp"
#include "slash/core/text.hpp"
#include "slash/importer/godot_text.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::importer::godot {


inline Value make_kind(Value::Kind kind) {
    Value value;
    value.kind = kind;
    return value;
}

inline Value make_int(std::int64_t number) {
    Value value = make_kind(Value::Kind::Int);
    value.integer = number;
    return value;
}

inline Value make_string(std::string text, Value::Kind kind = Value::Kind::String) {
    Value value = make_kind(kind);
    value.text = std::move(text);
    return value;
}

inline Value make_call(std::string name, std::vector<Value> items = {}) {
    Value value = make_kind(Value::Kind::Call);
    value.text = std::move(name);
    value.items = std::move(items);
    return value;
}

inline Value byte_array(std::string_view bytes) {
    Value out = make_call("PackedByteArray");
    if (!bytes.empty()) {
        out.items.push_back(make_string(base64_encode(bytes)));
    }
    return out;
}


// NOLINTNEXTLINE(performance-enum-size)
enum : std::uint32_t {
    kVariantNil = 1,
    kVariantBool = 2,
    kVariantInt = 3,
    kVariantFloat = 4,
    kVariantString = 5,
    kVariantVector2 = 10,
    kVariantRect2 = 11,
    kVariantVector3 = 12,
    kVariantPlane = 13,
    kVariantQuaternion = 14,
    kVariantAabb = 15,
    kVariantBasis = 16,
    kVariantTransform3d = 17,
    kVariantTransform2d = 18,
    kVariantColor = 20,
    kVariantNodePath = 22,
    kVariantRid = 23,
    kVariantObject = 24,
    kVariantInputEvent = 25,
    kVariantDictionary = 26,
    kVariantArray = 30,
    kVariantPackedByteArray = 31,
    kVariantPackedInt32Array = 32,
    kVariantPackedFloat32Array = 33,
    kVariantPackedStringArray = 34,
    kVariantPackedVector3Array = 35,
    kVariantPackedColorArray = 36,
    kVariantPackedVector2Array = 37,
    kVariantInt64 = 40,
    kVariantDouble = 41,
    kVariantCallable = 42,
    kVariantSignal = 43,
    kVariantStringName = 44,
    kVariantVector2i = 45,
    kVariantRect2i = 46,
    kVariantVector3i = 47,
    kVariantPackedInt64Array = 48,
    kVariantPackedFloat64Array = 49,
    kVariantVector4 = 50,
    kVariantVector4i = 51,
    kVariantProjection = 52,
    kVariantPackedVector4Array = 53,
};

// NOLINTNEXTLINE(performance-enum-size)
enum : std::uint32_t {
    kObjectEmpty = 0,
    kObjectExternalResource = 1,
    kObjectInternalResource = 2,
    kObjectExternalResourceIndex = 3,
};

// NOLINTNEXTLINE(performance-enum-size)
enum : std::uint32_t {
    kFlagNamedSceneIds = 1,
    kFlagUids = 2,
    kFlagRealIsDouble = 4,
    kFlagHasScriptClass = 8,
};

constexpr std::uint32_t kFormatVersion = 6;
constexpr std::uint32_t kFormatNoNodePathProperty = 3;
constexpr int kReservedFields = 11;

constexpr int kMaxDepth = 512;

constexpr std::int32_t kNoParentSaved = 0x7FFFFFFF;
constexpr std::uint32_t kNameIndexBits = 18;
constexpr std::int32_t kFlagIdIsPath = 1 << 30;
constexpr std::int32_t kTypeInstantiated = 0x7FFFFFFF;
constexpr std::int32_t kFlagInstanceIsPlaceholder = 1 << 30;
constexpr std::int32_t kFlagPathPropertyIsNode = 1 << 30;
constexpr std::int32_t kFlagMask = (1 << 24) - 1;
constexpr std::int32_t kPackedSceneVersion = 3;
constexpr std::int32_t kConnectPersist = 2;


// NOLINTNEXTLINE(performance-enum-size): a value's header stores it in 32 bits
enum class VariantType : std::uint32_t {
    Nil,
    Bool,
    Int,
    Float,
    String,
    Vector2,
    Vector2i,
    Rect2,
    Rect2i,
    Vector3,
    Vector3i,
    Transform2d,
    Vector4,
    Vector4i,
    Plane,
    Quaternion,
    Aabb,
    Basis,
    Transform3d,
    Projection,
    Color,
    StringName,
    NodePath,
    Rid,
    Object,
    Callable,
    Signal,
    Dictionary,
    Array,
    PackedByteArray,
    PackedInt32Array,
    PackedInt64Array,
    PackedFloat32Array,
    PackedFloat64Array,
    PackedStringArray,
    PackedVector2Array,
    PackedVector3Array,
    PackedColorArray,
    PackedVector4Array,
    Max
};

constexpr std::uint32_t kHeaderTypeMask = 0xFF;
constexpr std::uint32_t kHeaderFlag64 = 1U << 16U;
constexpr std::uint32_t kHeaderObjectAsId = 1U << 16U;

class ByteReader {
public:
    explicit ByteReader(std::string_view bytes) : bytes_(bytes) {}

    [[nodiscard]] std::uint8_t u8();
    [[nodiscard]] std::uint16_t u16();
    [[nodiscard]] std::uint32_t u32();
    [[nodiscard]] std::uint64_t u64();
    [[nodiscard]] float f32();
    [[nodiscard]] double f64();
    [[nodiscard]] std::string_view bytes(std::size_t size);
    void skip(std::size_t size) { static_cast<void>(bytes(size)); }
    void seek(std::size_t at);

    void set_big_endian(bool big) noexcept { big_endian_ = big; }
    [[nodiscard]] std::size_t position() const noexcept { return at_; }
    [[nodiscard]] std::size_t left() const noexcept { return bytes_.size() - at_; }
    [[nodiscard]] bool ok() const noexcept { return !failed_; }

private:
    std::string_view bytes_;
    std::size_t at_ = 0;
    bool big_endian_ = false;
    bool failed_ = false;
};

class ByteWriter {
public:
    void u8(std::uint32_t value);
    void u16(std::uint32_t value);
    void u32(std::uint32_t value);
    void u64(std::uint64_t value);
    void f32(float value);
    void f64(double value);
    void bytes(std::string_view data) { out_ += data; }
    void pad(std::size_t alignment);
    void patch_u64(std::size_t at, std::uint64_t value);

    [[nodiscard]] std::size_t size() const noexcept { return out_.size(); }
    [[nodiscard]] std::string take() { return std::move(out_); }

private:
    std::string out_;
};

[[nodiscard]] std::string uid_text(std::int64_t id);

[[nodiscard]] std::int64_t uid_id(std::string_view text);

[[nodiscard]] std::string zstd_store(std::string_view bytes);

[[nodiscard]] std::array<std::uint8_t, 16> md5_digest(std::string_view bytes);
[[nodiscard]] std::string md5_hex(std::string_view bytes);

struct BinaryResource {
    std::string type;
    std::vector<Section> sections;
};

[[nodiscard]] Result<BinaryResource> read_binary_resource(std::string_view bytes);

[[nodiscard]] Result<Section> read_binary_properties(std::string_view bytes);

[[nodiscard]] Result<Value> decode_variant(ByteReader& reader);

[[nodiscard]] Result<std::string> encode_variant(const Value& value);

[[nodiscard]] Result<std::vector<Section>> read_project_binary(std::string_view bytes);

[[nodiscard]] Result<std::string> zstd_decompress(std::string_view bytes, std::size_t size);

}
