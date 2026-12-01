#include "Animation/AnimData/AnimDataModel.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimSequence.h"
#include "Features/IModularFeatures.h"
#include "Modules/ModuleManager.h"
class FOriginalStageAnimationModule final : public IModuleInterface, public UE::Anim::DataModel::IAnimationDataModels {
    UClass* GetModelClass(UAnimSequenceBase* Sequence) const override {
        if(!Sequence)return nullptr;
        if(Sequence->GetOutermost()->GetName()==TEXT("/Game/OriginalPort/Characters/Fuka5196/Ani_Fuka_Ani") && Sequence->GetFName()==TEXT("Ani_Fuka_Ani"))return UAnimDataModel::StaticClass();
        static const FString Root(TEXT("/Game/OriginalPort/Stage/Level_MMD/Rigs/"));
        static const TSet<FName> Names={TEXT("AF_ball_movearound2"),TEXT("AF_Cabin_act"),TEXT("AF_Cabin_actRev"),TEXT("AF_Core_Anim"),TEXT("AF_jijia_1216_001")};
        return Names.Contains(Sequence->GetFName()) && Sequence->GetOutermost()->GetName()==Root+Sequence->GetName()?UAnimDataModel::StaticClass():nullptr;
    }
    void StartupModule() override {IModularFeatures::Get().RegisterModularFeature(GetModularFeatureName(),this);}
    void ShutdownModule() override {IModularFeatures::Get().UnregisterModularFeature(GetModularFeatureName(),this);}
};
IMPLEMENT_MODULE(FOriginalStageAnimationModule,OriginalStageAnimation)
