// The serializer a Robust server speaks, rebuilt from its libraries: which number stands for which type, and how each
// type is laid out (SpaceWizards.NetSerializer with RobustSerializer's own type serializers).
#pragma once
#include "clr.h"
#include <array>
#include <cstring>
#include <span>

namespace robust {

using Bytes = std::vector<uint8_t>;

std::string sha256Hex(std::string_view data);

// One decoded value of any type.
struct Value {
    const Type* type = nullptr;  // null for a null reference or an empty nullable
    int64_t i = 0;
    double f = 0;
    std::string s;             // strings and byte arrays
    std::vector<Value> items;  // fields in Universe::fields order, or elements
    const std::vector<Field>* fields = nullptr;

    explicit operator bool() const { return type != nullptr; }
    // A field by its C# name, property or field; a null value when the server's type has none.
    const Value& operator[](std::string_view field) const;
    // The same, to write to. A field the server's type does not have goes nowhere.
    Value& at(std::string_view field);
    // An array of map tiles, which can be millions, is kept as the first field of each (the TypeId), four bytes in s.
    size_t tiles() const { return s.size() / 4; }
    int32_t tile(size_t n) const {
        int32_t v;
        std::memcpy(&v, s.data() + n * 4, 4);
        return v;
    }
    bool is(std::string_view open) const { return type && type->open == open; }
};

struct Reader {
    std::span<const uint8_t> d;
    size_t at = 0;
    uint8_t byte();
    uint64_t varint();
    std::string_view take(size_t n);
    template <class T>
    T raw();
};

class Schema {
public:
    explicit Schema(Universe& u);

    std::string hash() const;      // what the server logs as "Serializer Types Hash"
    std::string manifest() const;  // the text behind it, one type a line
    size_t size() const { return byId_.size() - 2; }
    const Type* type(uint32_t id) const { return id < byId_.size() ? byId_[id] : nullptr; }

    std::vector<std::string> strings;  // the server's string table

    Value read(Reader& r, const Type* type);  // DeserializeDirect
    Value readObject(Reader& r);              // Deserialize: the type's number comes first

    // A new value with every field zero or null; whatever a server's build adds to a type is sent as that.
    Value make(std::string_view type);
    Value number(std::string_view type, double n);
    Value text(std::string_view s);
    void write(std::string& out, const Value& v, const Type* type);
    void writeObject(std::string& out, const Value& v);

private:
    enum class Kind : uint8_t {
        Object,
        Primitive,
        Array,
        ImmutableArray,
        Enum,
        Dictionary,
        Nullable,
        List,
        ListAsArray,
        HashSet,
        LinkedList,
        Fields,
        String,
        Floats,
        BitArray,
        Delta,
        Markup
    };
    struct Info {
        Kind kind;
        uint32_t id = 0;
        bool isStatic = false, direct = false;
        const Type* inner = nullptr;
        char primitive = 0;
        int floats = 0;
        const std::vector<Field>* fields = nullptr;
        std::vector<Field> delta;
    };
    Info classify(const Type* t);
    std::vector<const Type*> subtypes(const Type* t, const Info& i);
    Value zero(const Type* type);
    Value readIndirect(Reader& r, const Type* type);
    void writeIndirect(std::string& out, const Value& v, const Type* type);
    void writeElements(std::string& out, const Value& v, const Type* element);
    Value readElements(Reader& r, const Type* list, const Type* element);
    Value readMapped(Reader& r);
    Value readTiles(Reader& r, const Type* list, const Type* element);

    Universe& u_;
    std::vector<const Type*> byId_;
    std::map<const Type*, Info> info_;
    std::map<std::string, const Type*, std::less<>> byName_;
    const Type *string_, *object_;
    int depth_ = 0;
};

}  // namespace robust
