// Reads the types in a .NET assembly from its metadata (ECMA-335). The file is data: none of its code is run.
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace robust {

struct Type;

struct Field {
    std::string name;
    const Type* type = nullptr;
    int deltaIndex = -1;  // [NetworkedDeltaField(n)]
};

// One closed type. Interned: equal types are the same pointer.
struct Type {
    std::string name;      // Type.FullName
    std::string assembly;  // Assembly.FullName
    std::string open;      // the name without type arguments
    std::vector<const Type*> args;
    const Type* element = nullptr;  // of an array
    int asmIndex = -1, row = 0;     // the definition; asmIndex < 0 when it is outside the loaded assemblies
    bool value = false, sealed = false, abstract = false, isEnum = false;

    std::string qualified() const { return name + ", " + assembly; }
    bool isArray() const { return element != nullptr; }
};

class Assembly;

class Universe {
public:
    Universe();
    ~Universe();
    void load(const std::string& path);  // throws std::runtime_error
    void add(std::string data);          // an assembly, or what bare() made of one
    std::string bare(size_t n) const;    // the n-th assembly with only its types: no code, texts or resources

    // Every type that carries the attribute itself.
    std::vector<const Type*> withAttribute(std::string_view attribute);
    const Type* find(std::string_view fullName);                      // a loaded, not generic type; null when absent
    const Type* external(std::string_view fullName, bool valueType);  // a type of the .NET core library
    const Type* array(const Type* element);
    const Type* generic(std::string_view open, std::vector<const Type*> args, bool valueType);  // of the core library

    // Instance fields without [NonSerialized], base classes first, each class sorted by name: NetSerializer's order.
    const std::vector<Field>& fields(const Type* type);
    // Fields with a delta index, in its order.
    std::vector<Field> deltaFields(const Type* type);
    bool implements(const Type* type, std::string_view interfaceName);
    const Type* enumBase(const Type* type);
    std::map<std::string, int64_t> enumValues(std::string_view fullName);

private:
    friend class Assembly;
    const Type* intern(Type t);
    const Type* def(int asmIndex, int row, std::vector<const Type*> args);
    void collect(const Type* type, std::vector<Field>& out, bool sorted);

    std::vector<std::unique_ptr<Assembly>> asms_;
    std::map<std::string, std::unique_ptr<Type>> types_;
    std::map<const Type*, std::vector<Field>> fields_;
    std::string coreVersion_ = "10.0.0.0";
};

}  // namespace robust
