#pragma once
#include "../utils/utils.h"
#include <vector>
#include <string>
#include <string_view>
#include <unordered_map>

#include "../../valve/interfaces/interfaces.h" 

#define SCHEMA(className, fieldName, varName, type) \
type& varName() { \
    static uint32_t offset = SchemaManager::GetOffset(className, fieldName); \
    return *reinterpret_cast<type*>((uintptr_t)this + offset); \
}

class SchemaManager
{
public:
    static bool Setup();
    static uint32_t GetOffset(std::string_view className, std::string_view fieldName);
    // the first class that declares a field of this name (0 when none does); its name in foundClass
    static uint32_t FindOffset(const std::string& fieldName, std::string* foundClass = nullptr);
    // the field's offset, 0 when this build has no such field (no error logged: for lists that skip missing fields)
    static uint32_t FindOffsetIn(std::string_view className, std::string_view fieldName);
    // the class's size (CSchemaClassBinding +0x20), 0 when the class is not known
    static uint32_t GetClassSize(const std::string& className);
    // debug: the field at or below offset across these classes ("?" when none), its start in fieldStart
    // the first field after offset in this class (0 when none)
    static uint32_t NextFieldOffset(const std::string& className, uint32_t offset);
    static std::string NearestField(const std::vector<const char*>& classNames, uint32_t offset, uint32_t* fieldStart);
private:
    // looked up by string_view: hot paths read fields by name, a std::string per read was most of the cost
    struct NameHash
    {
        using is_transparent = void;
        size_t operator()(std::string_view name) const { return std::hash<std::string_view>{}(name); }
    };
    template <class T> using NameMap = std::unordered_map<std::string, T, NameHash, std::equal_to<>>;
    static inline NameMap<NameMap<uint32_t>> schemaData;
    static inline std::unordered_map<std::string, uint32_t> classSizes;
};