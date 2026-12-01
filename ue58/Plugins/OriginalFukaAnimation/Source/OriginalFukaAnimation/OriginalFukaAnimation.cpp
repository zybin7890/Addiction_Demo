#include "Animation/AnimData/AnimDataModel.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimSequence.h"
#include "Features/IModularFeatures.h"
#include "Modules/ModuleManager.h"

class FOriginalFukaAnimationModule final : public IModuleInterface, public UE::Anim::DataModel::IAnimationDataModels {
    UClass* GetModelClass(UAnimSequenceBase* Sequence) const override {
        static const FString Package(TEXT("/Game/OriginalPort/Characters/Fuka5196/Ani_Fuka_Ani"));
        return Sequence && Sequence->GetOutermost()->GetName()==Package && Sequence->GetFName()==TEXT("Ani_Fuka_Ani")
            ? UAnimDataModel::StaticClass() : nullptr;
    }
    void StartupModule() override {
        IModularFeatures::Get().RegisterModularFeature(GetModularFeatureName(),this);
    }
    void ShutdownModule() override {
        IModularFeatures::Get().UnregisterModularFeature(GetModularFeatureName(),this);
    }
};
IMPLEMENT_MODULE(FOriginalFukaAnimationModule,OriginalFukaAnimation)
