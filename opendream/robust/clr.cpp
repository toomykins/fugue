#include "clr.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace robust {
namespace {

enum Table {
    kTypeRef = 0x01,
    kTypeDef = 0x02,
    kField = 0x04,
    kMethodDef = 0x06,
    kInterfaceImpl = 0x09,
    kMemberRef = 0x0A,
    kConstant = 0x0B,
    kCustomAttribute = 0x0C,
    kTypeSpec = 0x1B,
    kAssembly = 0x20,
    kAssemblyRef = 0x23,
    kNestedClass = 0x29,
    kGenericParam = 0x2A,
    kTables = 0x2D,
};

// Column kinds: 2 and 4 are plain widths, kStr.. are heap indexes, 0x100 | table is an index, 0x200 | n a coded index.
enum : int { kStr = 5, kGuid, kBlob };
constexpr int T(int table) { return 0x100 | table; }
enum Coded {
    cTypeDefOrRef = 0x200,
    cHasConstant,
    cHasCustomAttribute,
    cHasFieldMarshal,
    cHasDeclSecurity,
    cMemberRefParent,
    cHasSemantics,
    cMethodDefOrRef,
    cMemberForwarded,
    cImplementation,
    cCustomAttributeType,
    cResolutionScope,
    cTypeOrMethodDef,
};
struct CodedKind {
    int bits;
    std::vector<int> tables;
};
const CodedKind kCoded[] = {
    {2, {0x02, 0x01, 0x1B}},
    {2, {0x04, 0x08, 0x17}},
    {5, {0x06, 0x04, 0x01, 0x02, 0x08, 0x09, 0x0A, 0x00, 0x0E, 0x17, 0x14,
         0x11, 0x1A, 0x1B, 0x20, 0x23, 0x26, 0x27, 0x28, 0x2A, 0x2C, 0x2B}},
    {1, {0x04, 0x08}},
    {2, {0x02, 0x06, 0x20}},
    {3, {0x02, 0x01, 0x1A, 0x06, 0x1B}},
    {1, {0x14, 0x17}},
    {1, {0x06, 0x0A}},
    {1, {0x04, 0x06}},
    {2, {0x26, 0x23, 0x27}},
    {3, {-1, -1, 0x06, 0x0A, -1}},
    {2, {0x00, 0x1A, 0x23, 0x01}},
    {1, {0x02, 0x06}},
};
const std::vector<int> kColumns[kTables] = {
    /*00*/ {2, kStr, kGuid, kGuid, kGuid},
    /*01*/ {cResolutionScope, kStr, kStr},
    /*02*/ {4, kStr, kStr, cTypeDefOrRef, T(0x04), T(0x06)},
    /*03*/ {T(0x04)},
    /*04*/ {2, kStr, kBlob},
    /*05*/ {T(0x06)},
    /*06*/ {4, 2, 2, kStr, kBlob, T(0x08)},
    /*07*/ {T(0x08)},
    /*08*/ {2, 2, kStr},
    /*09*/ {T(0x02), cTypeDefOrRef},
    /*0A*/ {cMemberRefParent, kStr, kBlob},
    /*0B*/ {2, cHasConstant, kBlob},
    /*0C*/ {cHasCustomAttribute, cCustomAttributeType, kBlob},
    /*0D*/ {cHasFieldMarshal, kBlob},
    /*0E*/ {2, cHasDeclSecurity, kBlob},
    /*0F*/ {2, 4, T(0x02)},
    /*10*/ {4, T(0x04)},
    /*11*/ {kBlob},
    /*12*/ {T(0x02), T(0x14)},
    /*13*/ {T(0x14)},
    /*14*/ {2, kStr, cTypeDefOrRef},
    /*15*/ {T(0x02), T(0x17)},
    /*16*/ {T(0x17)},
    /*17*/ {2, kStr, kBlob},
    /*18*/ {2, T(0x06), cHasSemantics},
    /*19*/ {T(0x02), cMethodDefOrRef, cMethodDefOrRef},
    /*1A*/ {kStr},
    /*1B*/ {kBlob},
    /*1C*/ {2, cMemberForwarded, kStr, T(0x1A)},
    /*1D*/ {4, T(0x04)},
    /*1E*/ {4, 4},
    /*1F*/ {4},
    /*20*/ {4, 2, 2, 2, 2, 4, kBlob, kStr, kStr},
    /*21*/ {4},
    /*22*/ {4, 4, 4},
    /*23*/ {2, 2, 2, 2, 4, kBlob, kStr, kStr, kBlob},
    /*24*/ {4, T(0x23)},
    /*25*/ {4, 4, 4, T(0x23)},
    /*26*/ {4, kStr, kBlob},
    /*27*/ {4, 4, kStr, kStr, cImplementation},
    /*28*/ {4, 4, kStr, cImplementation},
    /*29*/ {T(0x02), T(0x02)},
    /*2A*/ {2, 2, cTypeOrMethodDef, kStr},
    /*2B*/ {cMethodDefOrRef, kBlob},
    /*2C*/ {T(0x2A), cTypeDefOrRef},
};

struct Token {
    int table = -1, row = 0;
};

[[noreturn]] void bad(const std::string& what) { throw std::runtime_error(what); }

bool sameName(std::string_view a, std::string_view b) { return a == b; }

// A library may come from a server we know nothing of, so its types may be nested without end.
struct Deeper {
    static inline thread_local int depth = 0;
    Deeper() {
        if (++depth > 200) depth--, bad("metadata: nested too deep");
    }
    ~Deeper() { depth--; }
};

const char* primitiveName(int element) {
    static const char* const names[] = {nullptr, "Void",   "Boolean", "Char",   "SByte",  "Byte",   "Int16", "UInt16",
                                        "Int32", "UInt32", "Int64",   "UInt64", "Single", "Double", "String"};
    return element > 0 && element < 15 ? names[element]
           : element == 0x18           ? "IntPtr"
           : element == 0x19           ? "UIntPtr"
                                       : nullptr;
}

// The assembly that really holds a core library type; references name facades such as System.Runtime.
std::string coreHome(std::string_view name, const std::string& version) {
    const char* home = "System.Private.CoreLib";
    const char* token = "7cec85d7bea7798e";
    if (name.starts_with("System.Collections.Immutable.") || name.starts_with("System.Collections.Frozen.")) {
        home = "System.Collections.Immutable";
        token = "b03f5f7f11d50a3a";
    } else if (name == "System.Collections.Generic.LinkedList`1" || name == "System.Collections.Generic.SortedSet`1" ||
               name == "System.Collections.Generic.SortedDictionary`2") {
        home = "System.Collections";
        token = "b03f5f7f11d50a3a";
    }
    return std::string(home) + ", Version=" + version + ", Culture=neutral, PublicKeyToken=" + token;
}

// Abstract classes and interfaces outside the loaded assemblies; .NET names every interface I and a capital.
bool coreAbstract(std::string_view name) {
    if (name == "System.Enum" || name == "System.Array" || name == "System.Type" || name == "System.ValueType" ||
        name == "System.Delegate")
        return true;
    name.remove_prefix(name.rfind('.') + 1);
    return name.size() > 1 && name[0] == 'I' && name[1] >= 'A' && name[1] <= 'Z';
}

}  // namespace

class Assembly {
public:
    Assembly(Universe& u, int index, std::string data) : u_(u), index_(index), d_(std::move(data)) { open(); }

    // The metadata alone, with the three streams that are read here.
    std::string bare() const {
        auto word = [](std::string& s, uint32_t v) {
            for (int i = 0; i < 4; i++) s += char(v >> (8 * i));
        };
        // Places stay the same, but what is never read here becomes zeros, which compress to nothing.
        std::string tables(tablesSize_, 0), strings(stringsSize_, 0), blobs(blobsSize_, 0);
        const size_t first = *std::min_element(start_.begin(), start_.end()) - tables_;
        d_.copy(tables.data(), first, tables_);
        for (int t : {kTypeRef, kTypeDef, kField, kInterfaceImpl, kMemberRef, kConstant, kCustomAttribute, kTypeSpec,
                      kAssembly, kAssemblyRef, kNestedClass, kGenericParam}) {
            const size_t at = start_[t], size = size_t(rows_[t]) * size_t(width_[t]);
            d_.copy(tables.data() + (at - tables_), size, at);
            for (int row = 1; row <= rows_[t]; row++)
                for (size_t c = 0; c < kColumns[t].size(); c++) {
                    if (kColumns[t][c] == kStr) {
                        const uint32_t from = get(t, row, int(c));
                        str(from).copy(strings.data() + from, stringsSize_ - from);
                    } else if (kColumns[t][c] == kBlob) {
                        const uint32_t from = get(t, row, int(c));
                        const std::string_view b = blob(from);
                        const size_t end = size_t(b.data() + b.size() - d_.data()) - blobs_;
                        d_.copy(blobs.data() + from, end - from, blobs_ + from);
                    }
                }
        }
        const std::pair<const char*, const std::string&> streams[] = {
            {"#~", tables}, {"#Strings", strings}, {"#Blob", blobs}};
        std::string head = "BSJB", body;
        word(head, 0x00010001), word(head, 0), word(head, 0), word(head, 3 << 16);
        size_t at = head.size();
        for (auto& [n, s] : streams) at += 8 + (strlen(n) / 4 + 1) * 4;
        for (auto& [n, s] : streams) {
            word(head, uint32_t(at + body.size())), word(head, uint32_t(s.size()));
            std::string padded = n;
            padded.resize((padded.size() / 4 + 1) * 4);
            head += padded, body += s;
        }
        return head + body;
    }

    std::string name, fullName;

    int rows(int table) const { return rows_[table]; }
    uint32_t get(int table, int row, int column) const {
        if (row < 1 || row > rows_[table]) bad("metadata: row out of range");
        const auto& off = offsets_[table];
        size_t at = start_[table] + size_t(row - 1) * width_[table] + off[column];
        return off[column + 1] - off[column] == 2 ? u16(at) : u32(at);
    }
    std::string_view str(uint32_t at) const {
        size_t p = strings_ + at;
        if (at >= stringsSize_) bad("metadata: string out of range");
        return {d_.data() + p, strnlen(d_.data() + p, stringsSize_ - at)};
    }
    std::string_view blob(uint32_t at) const {
        if (at >= blobsSize_) bad("metadata: blob out of range");
        std::string_view s(d_.data() + blobs_ + at, blobsSize_ - at);
        uint32_t n = packed(s);
        if (n > s.size()) bad("metadata: blob out of range");
        return s.substr(0, n);
    }
    Token coded(int kind, uint32_t v) const {
        const CodedKind& k = kCoded[kind & 0xFF];
        uint32_t tag = v & ((1u << k.bits) - 1);
        if (tag >= k.tables.size()) bad("metadata: bad coded index");
        return {k.tables[tag], int(v >> k.bits)};
    }
    // The rows [first, second) that a list column of `row` owns.
    std::pair<int, int> range(int table, int row, int column, int target) const {
        int from = int(get(table, row, column));
        int to = row < rows(table) ? int(get(table, row + 1, column)) : rows(target) + 1;
        return {from, std::min(to, rows(target) + 1)};
    }

    std::string defName(int row) const {
        const Deeper deeper;
        auto it = outer_.find(row);
        std::string own(str(get(kTypeDef, row, 1)));
        if (it != outer_.end()) return defName(it->second) + "+" + own;
        std::string_view ns = str(get(kTypeDef, row, 2));
        return ns.empty() ? own : std::string(ns) + "." + own;
    }
    int find(std::string_view full) const {
        auto it = byName_.find(std::string(full));
        return it == byName_.end() ? 0 : it->second;
    }
    std::string refName(int row, int* scopeRow = nullptr) const {
        const Deeper deeper;
        Token scope = coded(cResolutionScope, get(kTypeRef, row, 0));
        std::string own(str(get(kTypeRef, row, 1)));
        if (scope.table == kTypeRef) return refName(scope.row, scopeRow) + "+" + own;
        if (scopeRow) *scopeRow = scope.table == kAssemblyRef ? scope.row : 0;
        std::string_view ns = str(get(kTypeRef, row, 2));
        return ns.empty() ? own : std::string(ns) + "." + own;
    }

    // The type a TypeDef, TypeRef or TypeSpec token names.
    const Type* resolve(Token t, const std::vector<const Type*>& ctx, std::vector<const Type*> args = {},
                        bool value = false) {
        if (t.row == 0) return nullptr;
        if (t.table == kTypeDef) return u_.def(index_, t.row, std::move(args));
        if (t.table == kTypeSpec) {
            std::string_view s = blob(get(kTypeSpec, t.row, 0));
            return sig(s, ctx);
        }
        int scope = 0;
        std::string full = refName(t.row, &scope);
        std::string home;
        if (scope) {
            home = str(get(kAssemblyRef, scope, 6));
            for (size_t i = 0; i < u_.asms_.size(); i++) {
                if (u_.asms_[i]->name != home) continue;
                if (int row = u_.asms_[i]->find(full)) return u_.def(int(i), row, std::move(args));
            }
        }
        Type x;
        x.open = full;
        x.args = std::move(args);
        x.value = value;
        x.abstract = coreAbstract(full);
        std::string version = scope ? this->version(kAssemblyRef, scope, 0) : "0.0.0.0";
        if (home.starts_with("System.") || home == "netstandard" || home == "mscorlib" || home.empty()) {
            x.assembly = coreHome(full, version);
        } else {
            std::string token;
            for (unsigned char c : blob(get(kAssemblyRef, scope, 5))) {
                char hex[3];
                snprintf(hex, sizeof hex, "%02x", c);
                token += hex;
            }
            x.assembly =
                home + ", Version=" + version + ", Culture=neutral, PublicKeyToken=" + (token.empty() ? "null" : token);
        }
        return u_.intern(std::move(x));
    }

    const Type* sig(std::string_view& s, const std::vector<const Type*>& ctx) {
        const Deeper deeper;
        if (s.empty()) bad("metadata: short signature");
        int e = uint8_t(s[0]);
        s.remove_prefix(1);
        if (const char* p = primitiveName(e)) return u_.external(std::string("System.") + p, e != 0x0E);
        switch (e) {
            case 0x1C: return u_.external("System.Object", false);
            case 0x1D: return u_.array(sig(s, ctx));
            case 0x11:
            case 0x12: {
                const Type* t = resolve(coded(cTypeDefOrRef, packed(s)), ctx, {}, e == 0x11);
                if (!t) bad("metadata: no such type");
                return t;
            }
            case 0x13: {
                uint32_t n = packed(s);
                if (n >= ctx.size()) bad("metadata: unbound type parameter");
                return ctx[n];
            }
            case 0x15: {
                bool value = uint8_t(s.at(0)) == 0x11;
                s.remove_prefix(1);
                Token t = coded(cTypeDefOrRef, packed(s));
                uint32_t n = packed(s);
                std::vector<const Type*> args;
                for (uint32_t i = 0; i < n; i++) args.push_back(sig(s, ctx));
                const Type* made = resolve(t, ctx, std::move(args), value);
                if (!made) bad("metadata: no such type");
                return made;
            }
            case 0x1F:
            case 0x20: packed(s); return sig(s, ctx);
            default: bad("metadata: unsupported element type " + std::to_string(e));
        }
    }

    // The class whose constructor a CustomAttribute row calls.
    std::string attributeName(int row) const {
        Token ctor = coded(cCustomAttributeType, get(kCustomAttribute, row, 1));
        if (ctor.table == kMemberRef) {
            Token parent = coded(cMemberRefParent, get(kMemberRef, ctor.row, 0));
            return parent.table == kTypeRef ? refName(parent.row) : parent.table == kTypeDef ? defName(parent.row) : "";
        }
        int lo = 1, hi = rows(kTypeDef);
        while (lo < hi) {
            int mid = (lo + hi + 1) / 2;
            if (int(get(kTypeDef, mid, 5)) <= ctor.row)
                lo = mid;
            else
                hi = mid - 1;
        }
        return defName(lo);
    }

    static uint32_t packed(std::string_view& s) {
        auto at = [&](size_t i) -> uint32_t {
            if (i >= s.size()) bad("metadata: short blob");
            return uint8_t(s[i]);
        };
        uint32_t b = at(0);
        if (!(b & 0x80)) return s.remove_prefix(1), b;
        if (!(b & 0x40)) {
            uint32_t v = (b & 0x3F) << 8 | at(1);
            return s.remove_prefix(2), v;
        }
        uint32_t v = (b & 0x1F) << 24 | at(1) << 16 | at(2) << 8 | at(3);
        return s.remove_prefix(4), v;
    }
    std::string version(int table, int row, int column) const {
        std::string v;
        for (int i = 0; i < 4; i++) v += (i ? "." : "") + std::to_string(get(table, row, column + i));
        return v;
    }

    std::vector<std::pair<int, int>> attributes;  // table << 24 | row, CustomAttribute row
    std::vector<bool> genericDef;

private:
    uint16_t u16(size_t at) const {
        if (at + 2 > d_.size()) bad("metadata: truncated file");
        return uint16_t(uint8_t(d_[at]) | uint8_t(d_[at + 1]) << 8);
    }
    uint32_t u32(size_t at) const { return u16(at) | uint32_t(u16(at + 2)) << 16; }

    void open() {
        size_t meta = 0;
        if (!d_.starts_with("BSJB")) meta = findMetadata();
        readMetadata(meta);
    }
    size_t findMetadata() const {
        if (u16(0) != 0x5A4D) bad("not a .NET assembly");
        size_t pe = u32(0x3C);
        int sections = u16(pe + 6), optional = u16(pe + 20);
        size_t opt = pe + 24;
        size_t dirs = opt + (u16(opt) == 0x20B ? 112 : 96);
        uint32_t cliRva = u32(dirs + 14 * 8);
        auto offset = [&](uint32_t rva) -> size_t {
            for (int i = 0; i < sections; i++) {
                size_t s = opt + optional + size_t(i) * 40;
                uint32_t va = u32(s + 12), raw = u32(s + 16);
                if (rva >= va && rva < va + raw) return u32(s + 20) + (rva - va);
            }
            bad("not a .NET assembly");
        };
        return offset(u32(offset(cliRva) + 8));
    }
    void readMetadata(size_t meta) {
        size_t p = meta + 16 + u32(meta + 12);
        int streams = u16(p + 2);
        p += 4;
        size_t tables = 0;
        for (int i = 0; i < streams; i++) {
            size_t at = meta + u32(p), size = u32(p + 4);
            if (at + size > d_.size()) bad("metadata: truncated file");
            const std::string n(d_.data() + p + 8, strnlen(d_.data() + p + 8, std::min<size_t>(d_.size() - p - 8, 32)));
            if (n == "#~") tables = tables_ = at, tablesSize_ = size;
            if (n == "#Strings") strings_ = at, stringsSize_ = size;
            if (n == "#Blob") blobs_ = at, blobsSize_ = size;
            p += 8 + (n.size() / 4 + 1) * 4;
        }
        if (!tables) bad("metadata: no tables");
        int heaps = uint8_t(d_.at(tables + 6));
        uint64_t present = u32(tables + 8) | uint64_t(u32(tables + 12)) << 32;
        p = tables + 24;
        for (int t = 0; t < 64; t++) {
            if (!(present >> t & 1)) continue;
            if (t >= kTables) bad("metadata: unknown table");
            if (u32(p) > d_.size()) bad("metadata: truncated file");
            rows_[t] = int(u32(p));
            p += 4;
        }
        for (int t = 0; t < kTables; t++) {
            offsets_[t] = {0};
            for (int c : kColumns[t]) offsets_[t].push_back(offsets_[t].back() + columnWidth(c, heaps));
            width_[t] = offsets_[t].back();
            start_[t] = p;
            p += size_t(rows_[t]) * width_[t];
        }
        if (p > d_.size()) bad("metadata: truncated file");

        name = str(get(kAssembly, 1, 7));
        fullName = name + ", Version=" + version(kAssembly, 1, 1) + ", Culture=neutral, PublicKeyToken=null";
        for (int i = 1; i <= rows(kNestedClass); i++)
            outer_[int(get(kNestedClass, i, 0))] = int(get(kNestedClass, i, 1));
        for (int i = 1; i <= rows(kTypeDef); i++) byName_[defName(i)] = i;
        for (int i = 1; i <= rows(kCustomAttribute); i++) {
            Token t = coded(cHasCustomAttribute, get(kCustomAttribute, i, 0));
            attributes.push_back({t.table << 24 | t.row, i});
        }
        std::sort(attributes.begin(), attributes.end());
        genericDef.resize(size_t(rows(kTypeDef)) + 1);
        for (int i = 1; i <= rows(kGenericParam); i++) {
            Token t = coded(cTypeOrMethodDef, get(kGenericParam, i, 2));
            if (t.table == kTypeDef) genericDef.at(size_t(t.row)) = true;
        }
    }
    int columnWidth(int c, int heaps) const {
        if (c == 2 || c == 4) return c;
        if (c == kStr) return heaps & 1 ? 4 : 2;
        if (c == kGuid) return heaps & 2 ? 4 : 2;
        if (c == kBlob) return heaps & 4 ? 4 : 2;
        if (c < 0x200) return rows_[c & 0xFF] > 0xFFFF ? 4 : 2;
        const CodedKind& k = kCoded[c & 0xFF];
        int most = 0;
        for (int t : k.tables)
            if (t >= 0) most = std::max(most, rows_[t]);
        return most >= 1 << (16 - k.bits) ? 4 : 2;
    }

    Universe& u_;
    int index_;
    std::string d_;
    size_t tables_ = 0, tablesSize_ = 0;
    size_t strings_ = 0, stringsSize_ = 0, blobs_ = 0, blobsSize_ = 0;
    std::array<int, 64> rows_{};
    std::array<std::vector<int>, kTables> offsets_;
    std::array<int, kTables> width_{};
    std::array<size_t, kTables> start_{};
    std::map<int, int> outer_;
    std::map<std::string, int> byName_;
};

Universe::Universe() = default;
Universe::~Universe() = default;

void Universe::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) bad("cannot open " + path);
    add(std::string(std::istreambuf_iterator<char>(f), {}));
}

void Universe::add(std::string data) {
    asms_.push_back(std::make_unique<Assembly>(*this, int(asms_.size()), std::move(data)));
}

std::string Universe::bare(size_t n) const { return asms_.at(n)->bare(); }

const Type* Universe::intern(Type t) {
    // The names of generic types say how many arguments they take; a nested one's add up.
    if (!t.element && (t.asmIndex < 0 || !t.args.empty())) {
        size_t wanted = 0;
        for (size_t at = t.open.find('`'); at != std::string::npos; at = t.open.find('`', at + 1))
            wanted += size_t(std::max(0, std::atoi(t.open.c_str() + at + 1)));
        if (wanted != t.args.size() || std::ranges::count(t.args, nullptr)) bad("metadata: wrong type arguments");
    }
    t.name = t.open;
    if (!t.args.empty()) {
        t.name += "[";
        for (size_t i = 0; i < t.args.size(); i++) t.name += (i ? ",[" : "[") + t.args[i]->qualified() + "]";
        t.name += "]";
    }
    if (t.element) t.name = t.element->name + "[]";
    if (t.name.size() > 65536 || types_.size() > 100000) bad("metadata: types without end");
    auto& slot = types_[t.name + ", " + t.assembly];
    if (!slot) slot = std::make_unique<Type>(std::move(t));
    return slot.get();
}

const Type* Universe::external(std::string_view fullName, bool valueType) {
    Type t;
    t.open = fullName;
    t.assembly = coreHome(fullName, coreVersion_);
    t.value = valueType;
    t.sealed = valueType || fullName == "System.String";
    return intern(std::move(t));
}

const Type* Universe::array(const Type* element) {
    Type t;
    t.element = element;
    t.assembly = element->assembly;
    t.sealed = true;
    return intern(std::move(t));
}

const Type* Universe::generic(std::string_view open, std::vector<const Type*> args, bool valueType) {
    Type t;
    t.open = open;
    t.args = std::move(args);
    t.value = valueType;
    t.assembly = coreHome(open, coreVersion_);
    return intern(std::move(t));
}

const Type* Universe::def(int asmIndex, int row, std::vector<const Type*> args) {
    Assembly& a = *asms_[size_t(asmIndex)];
    Type t;
    t.open = a.defName(row);
    t.assembly = a.fullName;
    t.asmIndex = asmIndex;
    t.row = row;
    t.args = std::move(args);
    uint32_t flags = a.get(kTypeDef, row, 0);
    t.sealed = flags & 0x100;
    t.abstract = flags & 0xA0;  // abstract or an interface
    Token base = a.coded(cTypeDefOrRef, a.get(kTypeDef, row, 3));
    if (base.row && base.table == kTypeRef) {
        std::string b = a.refName(base.row);
        t.isEnum = b == "System.Enum";
        t.value = t.isEnum || b == "System.ValueType";
    }
    return intern(std::move(t));
}

std::vector<const Type*> Universe::withAttribute(std::string_view attribute) {
    std::vector<const Type*> out;
    for (size_t i = 0; i < asms_.size(); i++) {
        Assembly& a = *asms_[i];
        for (auto [owner, row] : a.attributes) {
            if (owner >> 24 == kTypeDef && sameName(a.attributeName(row), attribute))
                out.push_back(def(int(i), owner & 0xFFFFFF, {}));
        }
    }
    return out;
}

const Type* Universe::find(std::string_view fullName) {
    for (size_t i = 0; i < asms_.size(); i++)
        if (int row = asms_[i]->find(fullName)) return def(int(i), row, {});
    return nullptr;
}

void Universe::collect(const Type* type, std::vector<Field>& out, bool sorted) {
    const Deeper deeper;
    if (type->asmIndex < 0) {
        // Core library types have no metadata here, so the few that travel are written down.
        auto add = [&](const char* n, const char* t) {
            out.push_back({n, external(std::string("System.") + t, true)});
        };
        const std::string& n = type->open;
        if (n == "System.Object" || n == "System.ValueType" || n == "System.Attribute" || n == "System.EventArgs")
            return;
        if (n == "System.Guid") {
            add("_a", "Int32"), add("_b", "Int16"), add("_c", "Int16");
            for (char c = 'd'; c <= 'k'; c++) out.push_back({std::string("_") + c, external("System.Byte", true)});
        } else if (n == "System.TimeSpan") {
            add("_ticks", "Int64");
        } else if (n == "System.Collections.Generic.KeyValuePair`2") {
            out.push_back({"key", type->args[0]}), out.push_back({"value", type->args[1]});
        } else if (n == "System.Collections.Generic.Stack`1") {
            out.push_back({"_array", array(type->args[0])}), add("_size", "Int32"), add("_version", "Int32");
        } else if (n.starts_with("System.ValueTuple`") && type->args.size() < 8) {
            for (size_t i = 0; i < type->args.size(); i++)
                out.push_back({"Item" + std::to_string(i + 1), type->args[i]});
        } else {
            bad("no field list for " + type->qualified());
        }
        return;
    }
    Assembly& a = *asms_[size_t(type->asmIndex)];
    if (const Type* base = a.resolve(a.coded(cTypeDefOrRef, a.get(kTypeDef, type->row, 3)), type->args))
        collect(base, out, sorted);
    std::vector<Field> own;
    auto [from, to] = a.range(kTypeDef, type->row, 4, kField);
    for (int f = from; f < to; f++) {
        uint32_t flags = a.get(kField, f, 0);
        if (flags & (0x10 | 0x40 | 0x80)) continue;  // static, literal, [NonSerialized]
        std::string_view s = a.blob(a.get(kField, f, 2));
        if (s.empty() || s[0] != 0x06) bad("metadata: bad field signature");
        s.remove_prefix(1);
        Field x;
        x.name = a.str(a.get(kField, f, 1));
        x.type = a.sig(s, type->args);
        for (auto it = std::lower_bound(a.attributes.begin(), a.attributes.end(), std::pair{kField << 24 | f, 0});
             it != a.attributes.end() && it->first == (kField << 24 | f); ++it) {
            if (a.attributeName(it->second) != "Robust.Shared.GameObjects.NetworkedDeltaFieldAttribute") continue;
            std::string_view v = a.blob(a.get(kCustomAttribute, it->second, 2));
            if (v.size() >= 6) x.deltaIndex = uint8_t(v[2]);
        }
        own.push_back(std::move(x));
    }
    if (sorted)
        std::stable_sort(own.begin(), own.end(), [](const Field& l, const Field& r) { return l.name < r.name; });
    out.insert(out.end(), own.begin(), own.end());
}

const std::vector<Field>& Universe::fields(const Type* type) {
    auto [it, fresh] = fields_.try_emplace(type);
    if (fresh) collect(type, it->second, true);
    return it->second;
}

std::vector<Field> Universe::deltaFields(const Type* type) {
    std::vector<Field> out;
    for (const Field& f : fields(type))
        if (f.deltaIndex >= 0) out.push_back(f);
    std::stable_sort(out.begin(), out.end(),
                     [](const Field& l, const Field& r) { return l.deltaIndex < r.deltaIndex; });
    return out;
}

bool Universe::implements(const Type* type, std::string_view interfaceName) {
    const Deeper deeper;
    if (type->open == interfaceName) return true;
    if (type->asmIndex < 0 || type->isArray()) return false;
    Assembly& a = *asms_[size_t(type->asmIndex)];
    for (int i = 1; i <= a.rows(kInterfaceImpl); i++) {
        if (int(a.get(kInterfaceImpl, i, 0)) != type->row) continue;
        const Type* t = a.resolve(a.coded(cTypeDefOrRef, a.get(kInterfaceImpl, i, 1)), type->args);
        if (t && implements(t, interfaceName)) return true;
    }
    const Type* base = a.resolve(a.coded(cTypeDefOrRef, a.get(kTypeDef, type->row, 3)), type->args);
    return base && implements(base, interfaceName);
}

const Type* Universe::enumBase(const Type* type) {
    Assembly& a = *asms_.at(size_t(type->asmIndex));
    auto [from, to] = a.range(kTypeDef, type->row, 4, kField);
    for (int f = from; f < to; f++) {
        if (a.get(kField, f, 0) & 0x10) continue;
        std::string_view s = a.blob(a.get(kField, f, 2));
        if (s.empty()) break;
        s.remove_prefix(1);
        return a.sig(s, {});
    }
    bad("metadata: enum without a value");
}

std::map<std::string, int64_t> Universe::enumValues(std::string_view fullName) {
    std::map<std::string, int64_t> out;
    for (auto& p : asms_) {
        Assembly& a = *p;
        int row = a.find(fullName);
        if (!row) continue;
        auto [from, to] = a.range(kTypeDef, row, 4, kField);
        for (int c = 1; c <= a.rows(kConstant); c++) {
            Token owner = a.coded(cHasConstant, a.get(kConstant, c, 1));
            if (owner.table != kField || owner.row < from || owner.row >= to) continue;
            std::string_view v = a.blob(a.get(kConstant, c, 2));
            int element = int(a.get(kConstant, c, 0) & 0xFF);
            uint64_t n = 0;
            for (size_t i = 0; i < v.size() && i < 8; i++) n |= uint64_t(uint8_t(v[i])) << (8 * i);
            bool isSigned = element == 4 || element == 6 || element == 8;
            if (isSigned && !v.empty() && v.size() < 8 && v.back() & 0x80) n |= ~uint64_t(0) << (8 * v.size());
            out[std::string(a.str(a.get(kField, owner.row, 1)))] = int64_t(n);
        }
        break;
    }
    return out;
}

}  // namespace robust
