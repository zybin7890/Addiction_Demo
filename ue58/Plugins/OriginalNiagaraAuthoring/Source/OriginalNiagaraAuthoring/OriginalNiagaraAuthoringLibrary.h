#pragma once
#include "Kismet/BlueprintFunctionLibrary.h"
#include "OriginalNiagaraAuthoringLibrary.generated.h"
class UNiagaraSystem;
UCLASS()
class UOriginalNiagaraAuthoringLibrary : public UBlueprintFunctionLibrary {
    GENERATED_BODY()
public:
    UFUNCTION(BlueprintCallable,Category="Original Niagara")
    static bool SetInputExpression(UObject* TypedInput, const FString& Expression, bool bSpawnInfo = false);
    UFUNCTION(BlueprintCallable,Category="Original Niagara")
    static void SetOriginalUserDefaults(UNiagaraSystem* System);
    UFUNCTION(BlueprintCallable,Category="Original Niagara")
    static FString DescribeEmitter(UNiagaraSystem* System);
    UFUNCTION(BlueprintCallable,Category="Original Niagara")
    static bool CompileNow(UNiagaraSystem* System);
};
