/*
* Copyright (c) Galib Arrieta (aka lumbermixalot@github, aka galibzon@github).
*
* SPDX-License-Identifier: Apache-2.0 OR MIT
*
*/

#include <AzCore/Asset/AssetSerializer.h>
#include <AzCore/Serialization/SerializeContext.h>
#include <AzCore/Serialization/EditContext.h>

#include <VolumetricClouds/VolumetricCloudsTypeIds.h>
#include "CloudMaterialProperties.h"

namespace VolumetricClouds
{
    AZ_CLASS_ALLOCATOR_IMPL(CloudMaterialProperties, AZ::SystemAllocator);
    AZ_TYPE_INFO_WITH_NAME_IMPL(CloudMaterialProperties, "VolumetricClouds::CloudMaterialProperties", CloudMaterialPropertiesTypeId);
    AZ_RTTI_NO_TYPE_INFO_IMPL(CloudMaterialProperties);

    static AZStd::string CloudMaterialPropertiesToString(const CloudMaterialProperties& cmp)
    {
        return AZStd::string::format("<aCoeff=%.3f, sCoeff=%.3f, G=%.3f, abc=(%.3f, %.3f, %.3f)>"
            , cmp.m_absorptionCoefficient, cmp.m_scatteringCoefficient, cmp.m_henyeyGreensteinG
            , cmp.m_multiScatteringA, cmp.m_multiScatteringB, cmp.m_multiScatteringC);
    }

    void CloudMaterialProperties::Reflect(AZ::ReflectContext* context)
    {
        if (auto serializeContext = azrtti_cast<AZ::SerializeContext*>(context))
        {
            serializeContext->Class<CloudMaterialProperties>()
                ->Version(1)
                ->Field("AbsorptionCoefficent", &CloudMaterialProperties::m_absorptionCoefficient)
                ->Field("ScatteringCoefficient", &CloudMaterialProperties::m_scatteringCoefficient)
                ->Field("HenyeyGreensteinG", &CloudMaterialProperties::m_henyeyGreensteinG)
                ->Field("PhaseBackLobeG", &CloudMaterialProperties::m_phaseBackLobeG)
                ->Field("PhaseBackLobeWeight", &CloudMaterialProperties::m_phaseBackLobeWeight)
                ->Field("RadianceScale", &CloudMaterialProperties::m_radianceScale)
                ->Field("AttenuationA", &CloudMaterialProperties::m_multiScatteringA)
                ->Field("ContributionB", &CloudMaterialProperties::m_multiScatteringB)
                ->Field("ExcentricityAttenuationC", &CloudMaterialProperties::m_multiScatteringC)
                ;

            if (auto editContext = serializeContext->GetEditContext())
            {
                editContext->Class<CloudMaterialProperties>(
                    "CloudMaterialProperties", "Physical properties of the clouds.")
                    ->ClassElement(AZ::Edit::ClassElements::EditorData, "")
                    ->Attribute(AZ::Edit::Attributes::AutoExpand, true)
                    ->Attribute(AZ::Edit::Attributes::Visibility, AZ::Edit::PropertyVisibility::Show)
                    ->DataElement(AZ::Edit::UIHandlers::Slider, &CloudMaterialProperties::m_absorptionCoefficient, "Absorption Coefficient", "Beer's Law absorption coefficient. Water droplets absorb almost no visible light: typically 0.0001 m-1.")
                        ->Attribute(AZ::Edit::Attributes::Suffix, " m-1")
                        ->Attribute(AZ::Edit::Attributes::Min, 0.0)
                        ->Attribute(AZ::Edit::Attributes::Max, 0.1)
                    ->DataElement(AZ::Edit::UIHandlers::Slider, &CloudMaterialProperties::m_scatteringCoefficient, "Scattering Coefficient", "Beer's Law scattering per metre at unit density. The layers use densities 0.25-0.6, so 0.32 gives the free path of a dense cumulus, 10-30 m. At 0.04 the cloud shell is hundreds of metres wide and the background shows through.")
                        ->Attribute(AZ::Edit::Attributes::Suffix, " m-1")
                        ->Attribute(AZ::Edit::Attributes::Min, 0.0)
                        ->Attribute(AZ::Edit::Attributes::Max, 1.0)
                    ->DataElement(AZ::Edit::UIHandlers::Slider, &CloudMaterialProperties::m_henyeyGreensteinG, "Excentricity", "Excentricity constant, g, in HenyeyGreenstein phase function. Typically 0.2. The closer to 1.0 the more forward scattering.")
                        ->Attribute(AZ::Edit::Attributes::Min, -0.99)
                        ->Attribute(AZ::Edit::Attributes::Max, 0.99)
                    ->DataElement(AZ::Edit::UIHandlers::Slider, &CloudMaterialProperties::m_phaseBackLobeG, "Back Lobe Excentricity", "Excentricity g of the backward Henyey-Greenstein lobe. Negative values scatter light back towards the sun.")
                        ->Attribute(AZ::Edit::Attributes::Min, -1.0)
                        ->Attribute(AZ::Edit::Attributes::Max, 0.0)
                    ->DataElement(AZ::Edit::UIHandlers::Slider, &CloudMaterialProperties::m_phaseBackLobeWeight, "Back Lobe Weight", "Share of the backward lobe in the dual-lobe phase function. Lower values give a brighter silver lining when looking towards the sun.")
                        ->Attribute(AZ::Edit::Attributes::Min, 0.0)
                        ->Attribute(AZ::Edit::Attributes::Max, 1.0)
                    ->DataElement(AZ::Edit::UIHandlers::Slider, &CloudMaterialProperties::m_radianceScale, "Radiance Scale", "Multiplier of the cloud light from the sun, the sky and the ground. It does not change the cloud opacity. Calibrate it with the debug view 11: a sunlit top of a thick cloud must match a white Lambertian surface of albedo 0.9.")
                        ->Attribute(AZ::Edit::Attributes::Min, 0.1)
                        ->Attribute(AZ::Edit::Attributes::Max, 4.0)
                        ->Attribute(AZ::Edit::Attributes::Step, 0.01f)
                        ->Attribute(AZ::Edit::Attributes::Decimals, 2)
                    ->ClassElement(AZ::Edit::ClassElements::Group, "Multiple Scattering Constants")
                    ->Attribute(AZ::Edit::Attributes::AutoExpand, true)
                        ->DataElement(AZ::Edit::UIHandlers::Slider, &CloudMaterialProperties::m_multiScatteringA, "a", "Octave Attenuation factor that affects the optical depth in Beer's Law evaluation. Default is 0.5")
                            ->Attribute(AZ::Edit::Attributes::Min, 0.0000001)
                            ->Attribute(AZ::Edit::Attributes::Max, 1.0)
                        ->DataElement(AZ::Edit::UIHandlers::Slider, &CloudMaterialProperties::m_multiScatteringB, "b", "Octave Contribution to the scattering coefficient. Default is 0.5")
                            ->Attribute(AZ::Edit::Attributes::Min, 0.0000001)
                            ->Attribute(AZ::Edit::Attributes::Max, 1.0)
                        ->DataElement(AZ::Edit::UIHandlers::Slider, &CloudMaterialProperties::m_multiScatteringC, "c", "Octave Excentricity Attenuation in Henyey-Greenstein Phase Function. Default is 0.5")
                            ->Attribute(AZ::Edit::Attributes::Min, 0.0000001)
                            ->Attribute(AZ::Edit::Attributes::Max, 1.0)
                    ->EndGroup()
                    ;
            }
        }
        auto behaviorContext = azrtti_cast<AZ::BehaviorContext*>(context);
        if (behaviorContext)
        {
            behaviorContext->Class<CloudMaterialProperties>()->
                Attribute(AZ::Script::Attributes::Scope, AZ::Script::Attributes::ScopeFlags::Common)->
                Attribute(AZ::Script::Attributes::Module, ScriptingModuleName)->
                Constructor<>()->
                    Attribute(AZ::Script::Attributes::Storage, AZ::Script::Attributes::StorageType::Value)->
                Property("absorptionCoefficient", &CloudMaterialProperties::GetAbsorptionCoefficient, &CloudMaterialProperties::SetAbsorptionCoefficient)->
                Property("scatteringCoefficient", &CloudMaterialProperties::GetScatteringCoefficient, &CloudMaterialProperties::SetScatteringCoefficient)->
                Property("excentricity", &CloudMaterialProperties::GetExcentricity, &CloudMaterialProperties::SetExcentricity)->
                Property("multiScatteringABC", &CloudMaterialProperties::GetMultiScatteringABC, &CloudMaterialProperties::SetMultiScatteringABC)->
                Method("ToString", &CloudMaterialPropertiesToString)->
                    Attribute(AZ::Script::Attributes::Operator, AZ::Script::Attributes::OperatorType::ToString)->
                Method("Clone", [](const CloudMaterialProperties& rhs) -> CloudMaterialProperties { return rhs; })
                ;
        }
    }

    bool CloudMaterialProperties::operator==(const CloudMaterialProperties& rhs) const
    {
        return AZ::IsClose(m_absorptionCoefficient, rhs.m_absorptionCoefficient) &&
               AZ::IsClose(m_scatteringCoefficient, rhs.m_scatteringCoefficient) &&
               AZ::IsClose(m_henyeyGreensteinG, rhs.m_henyeyGreensteinG) &&
               AZ::IsClose(m_phaseBackLobeG, rhs.m_phaseBackLobeG) &&
               AZ::IsClose(m_phaseBackLobeWeight, rhs.m_phaseBackLobeWeight) &&
               AZ::IsClose(m_radianceScale, rhs.m_radianceScale) &&
               AZ::IsClose(m_multiScatteringA, rhs.m_multiScatteringA) &&
               AZ::IsClose(m_multiScatteringB, rhs.m_multiScatteringB) &&
               AZ::IsClose(m_multiScatteringC, rhs.m_multiScatteringC)
               ;
    }

    bool CloudMaterialProperties::operator!=(const CloudMaterialProperties& rhs) const
    {
        return !(*this == rhs);
    }

    // Added for scripting reasons.
    float CloudMaterialProperties::GetAbsorptionCoefficient()
    {
        return m_absorptionCoefficient;
    }

    void  CloudMaterialProperties::SetAbsorptionCoefficient(float aCoeff)
    {
        m_absorptionCoefficient = aCoeff;
    }

    float CloudMaterialProperties::GetScatteringCoefficient()
    {
        return m_scatteringCoefficient;
    }
    
    void  CloudMaterialProperties::SetScatteringCoefficient(float sCoeff)
    {
        m_scatteringCoefficient = sCoeff;
    }
    
    float CloudMaterialProperties::GetExcentricity()
    {
        return m_henyeyGreensteinG;
    }

    void  CloudMaterialProperties::SetExcentricity(float excentricity)
    {
        m_henyeyGreensteinG = excentricity;
    }

    AZ::Vector3 CloudMaterialProperties::GetMultiScatteringABC()
    {
        return AZ::Vector3(m_multiScatteringA, m_multiScatteringB, m_multiScatteringC);
    }

    void CloudMaterialProperties::SetMultiScatteringABC(const AZ::Vector3& abc)
    {
        m_multiScatteringA = abc.GetX();
        m_multiScatteringB = abc.GetY();
        m_multiScatteringC = abc.GetZ();
    }

} // namespace VolumetricClouds
