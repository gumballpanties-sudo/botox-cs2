#include "schema.h"

bool SchemaManager::Setup()
{
    std::vector<std::string> modules = { "client.dll", "engine2.dll" };

    for (auto& module : modules)
    {
        CSchemaSystemTypeScope* pSchemaTypeScope = Interfaces::pSchemaSystem->FindTypeScopeForModule(module.c_str());
        if (!pSchemaTypeScope)
        {
            MESSAGE_ERROR("failed to find schema type scope for module: %s", module);
            continue;
        }

        auto pEntries = pSchemaTypeScope->pDeclaredClasses;
        if (!pEntries)
        {
            MESSAGE_ERROR("failed to get class container for module: %s", module);
            continue;
        }

        int classesFound = 0;
        int fieldsFound = 0;

        for (int i = 0; i < pSchemaTypeScope->uNumDeclaredClasses; i++)
        {
            CSchemaDeclaredClass* pDeclaredClass = pEntries[i].pDeclaredClass;
            if (!pDeclaredClass || !pDeclaredClass->pClass)
                continue;

            CSchemaClassBinding* pClass = pDeclaredClass->pClass;
            if (!pClass->szName || pClass->uNumFields == 0)
                continue;

            classesFound++;
            classSizes[pClass->szName] = pClass->uSize;

            for (int f = 0; f < pClass->uNumFields; f++)
            {
                CSchemaField& field = pClass->pFields[f];
                if (!field.szName)
                    continue;

                schemaData[pClass->szName][field.szName] = field.uOffset;
                fieldsFound++;
            }
        }

		MESSAGE_INFO("found %d classes and %d fields in module: %s", classesFound, fieldsFound, module.c_str());
    }

    if (schemaData.empty())
    {

        MESSAGE_ERROR("schema system setup failed: no schema data found.");
        return false;
    }

    MESSAGE_SUCCESS("schema system initialized");

    return true;
}

uint32_t SchemaManager::GetOffset(const std::string& className, const std::string& fieldName)
{
	return schemaData[className][fieldName];
}

uint32_t SchemaManager::FindOffsetIn(const std::string& className, const std::string& fieldName)
{
	auto classIt = schemaData.find(className);
	if (classIt == schemaData.end())
		return 0;

	auto fieldIt = classIt->second.find(fieldName);
	return fieldIt != classIt->second.end() ? fieldIt->second : 0;
}

uint32_t SchemaManager::GetClassSize(const std::string& className)
{
	auto it = classSizes.find(className);
	return it != classSizes.end() ? it->second : 0;
}

uint32_t SchemaManager::FindOffset(const std::string& fieldName, std::string* foundClass)
{
	for (const auto& [className, fields] : schemaData)
	{
		auto fieldIt = fields.find(fieldName);
		if (fieldIt == fields.end())
			continue;

		if (foundClass)
			*foundClass = className;
		return fieldIt->second;
	}

	MESSAGE_ERROR("schema field not found in any class: %s", fieldName.c_str());
	return 0;
}

std::string SchemaManager::NearestField(const std::vector<const char*>& classNames, uint32_t offset, uint32_t* fieldStart)
{
	std::string best = "?";
	uint32_t bestAt = 0;
	for (const char* className : classNames)
	{
		auto classIt = schemaData.find(className);
		if (classIt == schemaData.end())
			continue;
		for (const auto& [name, at] : classIt->second)
		{
			if (at <= offset && (best == "?" || at > bestAt))
			{
				best = std::string(className) + "::" + name;
				bestAt = at;
			}
		}
	}
	if (fieldStart)
		*fieldStart = bestAt;
	return best;
}

uint32_t SchemaManager::NextFieldOffset(const std::string& className, uint32_t offset)
{
	auto classIt = schemaData.find(className);
	if (classIt == schemaData.end())
		return 0;
	uint32_t best = 0;
	for (const auto& [name, at] : classIt->second)
		if (at > offset && (!best || at < best))
			best = at;
	return best;
}
