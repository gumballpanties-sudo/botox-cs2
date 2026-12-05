#pragma once
#include "../utils/utils.h"
#include <vector>
#include <string>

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
    static uint32_t GetOffset(const std::string& className, const std::string& fieldName);
    // the first class that declares a field of this name (0 when none does); its name in foundClass
    static uint32_t FindOffset(const std::string& fieldName, std::string* foundClass = nullptr);
    // the field's offset, 0 when this build has no such field (no error logged: for lists that skip missing fields)
    static uint32_t FindOffsetIn(const std::string& className, const std::string& fieldName);
    // the class's size (CSchemaClassBinding +0x20), 0 when the class is not known
    static uint32_t GetClassSize(const std::string& className);
    // debug: the field at or below offset across these classes ("?" when none), its start in fieldStart
    // the first field after offset in this class (0 when none)
    static uint32_t NextFieldOffset(const std::string& className, uint32_t offset);
    static std::string NearestField(const std::vector<const char*>& classNames, uint32_t offset, uint32_t* fieldStart);
private:
    static inline std::unordered_map<std::string, std::unordered_map<std::string, uint32_t>> schemaData;
    static inline std::unordered_map<std::string, uint32_t> classSizes;
};