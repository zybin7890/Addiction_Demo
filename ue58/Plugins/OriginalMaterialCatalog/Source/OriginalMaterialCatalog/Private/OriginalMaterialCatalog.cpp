#include "OriginalMaterialCatalog.h"
#include "Modules/ModuleManager.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, OriginalMaterialCatalog)

FOriginalMaterialInstanceRow UOriginalMaterialCatalogLibrary::ReadInstance(const UDataTable* Table, FName RowName)
{
    if (Table && Table->GetRowStruct() == FOriginalMaterialInstanceRow::StaticStruct())
    {
        if (const auto* Row = Table->FindRow<FOriginalMaterialInstanceRow>(RowName, TEXT("OriginalMaterialCatalog")))
        {
            return *Row;
        }
    }
    return {};
}
