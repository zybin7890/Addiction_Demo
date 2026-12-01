#pragma once

#include "CoreMinimal.h"
#include "Engine/DataTable.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Materials/MaterialInstanceConstant.h"
#include "OriginalMaterialCatalog.generated.h"

USTRUCT(BlueprintType)
struct ORIGINALMATERIALCATALOG_API FOriginalParameterKey
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") FString ParameterName;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") FString Association;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") int32 ParameterIndex = INDEX_NONE;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") FString ExpressionGuid;
};

USTRUCT(BlueprintType)
struct ORIGINALMATERIALCATALOG_API FOriginalScalarOverride : public FOriginalParameterKey
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") float Value = 0.0f;
};

USTRUCT(BlueprintType)
struct ORIGINALMATERIALCATALOG_API FOriginalVectorOverride : public FOriginalParameterKey
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") FLinearColor Value = FLinearColor::Black;
};

USTRUCT(BlueprintType)
struct ORIGINALMATERIALCATALOG_API FOriginalObjectReference
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") FString ObjectPath;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") FString ObjectName;
};

USTRUCT(BlueprintType)
struct ORIGINALMATERIALCATALOG_API FOriginalTextureOverride : public FOriginalParameterKey
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") FOriginalObjectReference Texture;
};

USTRUCT(BlueprintType)
struct ORIGINALMATERIALCATALOG_API FOriginalStaticSwitch : public FOriginalParameterKey
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") bool bValue = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") bool bOverride = false;
};

USTRUCT(BlueprintType)
struct ORIGINALMATERIALCATALOG_API FOriginalBaseProperties
{
    GENERATED_BODY()
    // Distinguishes absent cooked properties from explicitly serialized defaults.
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") TArray<FString> SerializedFields;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") bool bTwoSided = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") bool bOutline = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") bool bOverrideBlendMode = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") bool bOverrideTwoSided = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") FString BlendMode;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") FString ShadingModel;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") float OpacityMaskClipValue = 0.0f;
};

USTRUCT(BlueprintType)
struct ORIGINALMATERIALCATALOG_API FOriginalMaterialInstanceRow : public FTableRowBase
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") FString SourcePackage;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") TArray<FOriginalObjectReference> ParentChain;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") TArray<FOriginalScalarOverride> Scalars;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") TArray<FOriginalVectorOverride> Vectors;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") TArray<FOriginalTextureOverride> Textures;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") TArray<FOriginalStaticSwitch> StaticSwitches;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") FOriginalBaseProperties BaseProperties;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") TArray<FString> SerializedFlags;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") bool bHasStaticPermutationResource = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Source") bool bOutline = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Verified material") TSoftObjectPtr<UMaterialInstanceConstant> NativeInstance;
};

UCLASS()
class ORIGINALMATERIALCATALOG_API UOriginalMaterialCatalogLibrary : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()
public:
    UFUNCTION(BlueprintCallable, Category="Original Material Catalog")
    static FOriginalMaterialInstanceRow ReadInstance(const UDataTable* Table, FName RowName);
};
