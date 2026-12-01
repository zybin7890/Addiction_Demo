#pragma once
#include "Commandlets/Commandlet.h"
#include "OriginalFaceCheckCommandlet.generated.h"

UCLASS()
class UOriginalFaceCheckCommandlet : public UCommandlet
{
    GENERATED_BODY()
public:
    int32 Main(const FString& Params) override;
};
