/*
 * Copyright (c) Galib Arrieta (aka lumbermixalot@github, aka galibzon@github).
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */
 
#include <Atom/RPI.Public/RenderPipeline.h>
#include <Atom/RPI.Public/View.h>
#include <Atom/RPI.Public/Scene.h>
#include <Atom/RPI.Public/Pass/PassFilter.h>
#include <Atom/RPI.Public/Pass/PassSystem.h>
#include <Atom/RPI.Public/Image/AttachmentImagePool.h>
#include <Atom/RPI.Public/Image/ImageSystemInterface.h>

#include <Atom/RHI/FrameScheduler.h>
#include <Atom/RHI/PipelineState.h>

#include <AzCore/Console/IConsole.h>

#include <Renderer/CloudscapeFeatureProcessor.h>
#include "CloudscapeComputePass.h"

namespace VolumetricClouds
{
    // Отладочный вид марша: 1 - максимальная плотность объёма вдоль луча,
    // 2 - без плоского слоя, 3 - только плоский слой, 4 - без облаков,
    // 5 - альфа плоского слоя, 6 - плоский слой с 20 км, 7 - лист проб,
    // 8 - только солнце без серебряной каймы, 9 - только свет неба,
    // 10 - солнце с каймой без света неба, 11 - калибровка яркости.
    AZ_CVAR(uint32_t, r_cloudscapeVolumeMarchDebug, 0, nullptr, AZ::ConsoleFunctorFlags::Null,
        "Debug view of the cloud march: 1 max volume density along the ray, 2 no flat layer, 3 flat layer only, 4 no clouds, "
        "5 flat layer alpha, 6 flat layer from 20 km, 7 probe sheet, 8 sun without silver lining, 9 sky light only, 10 sun with silver lining only, "
        "11 brightness calibration.");
    // 0 - марш всюду считает шум, как до объёма; 1 - дальше 10 км читает объём.
    AZ_CVAR(uint32_t, r_cloudscapeVolumeEnabled, 1, nullptr, AZ::ConsoleFunctorFlags::Null,
        "0 marches the procedural noise everywhere, 1 reads the density volume beyond 10 km.");

    AZ::RPI::Ptr<CloudscapeComputePass> CloudscapeComputePass::Create(const AZ::RPI::PassDescriptor& descriptor)
    {
        AZ::RPI::Ptr<CloudscapeComputePass> pass = aznew CloudscapeComputePass(descriptor);
        return pass;
    }
    
    CloudscapeComputePass::CloudscapeComputePass(const AZ::RPI::PassDescriptor& descriptor)
        : AZ::RPI::ComputePass(descriptor)
    {
    }

    CloudscapeComputePass::~CloudscapeComputePass()
    {
    }
    
    void CloudscapeComputePass::InitializeInternal()
    {
        AZ::RPI::ComputePass::InitializeInternal();

        m_srgNeedsUpdate = (m_shaderConstantData != nullptr);
    }

    void CloudscapeComputePass::SetImageAttachmentBinding(uint32_t attachmentIndex, AZ::Data::Instance<AZ::RPI::AttachmentImage> attachmentImage)
    {
        const AZStd::string slotNameStr = AZStd::string::format("Output%u", attachmentIndex);
        const auto slotName = AZ::Name(slotNameStr);
        auto binding = FindAttachmentBinding(slotName);
        AZ_Assert(!!binding, "Failed to find attachment binding for slot %s", slotName.GetCStr());

        // By default, in the *.pass asset we have it as "NoBind" because during asset load time
        // we have no attachments. Attachments are actually created and defined at runtime by the CloudscapeFeatureProcessor.
        // Now that we know what the attachment should be, it is time to define the real shader constant name.
        // REMARK:
        // The real reason in the *.pass asset we start with "NoBind" is to avoid
        // harmless AZ::Errors related with the shaders m_cloudscapeOut[]
        // array binding. The bindings are actually known at runtime and not during
        // AZ::RPI::RenderPass::InitializeInternal().
        binding->m_shaderInputName = AZ::Name(attachmentIndex < 2 ? "m_cloudscapeOut" : "m_cloudTraceOut");

        AZ::RHI::ImageViewDescriptor viewDesc = AZ::RHI::ImageViewDescriptor::Create(attachmentImage->GetDescriptor().m_format,
            0, 0);
        binding->m_unifiedScopeDesc.SetAsImage(viewDesc);

        AttachImageToSlot(slotName, attachmentImage);
    }


    void CloudscapeComputePass::BuildInternal()
    {
        AZ::RPI::Scene* scene = m_pipeline->GetScene();
        auto* cloudscapeFeatureProcessor = scene->GetFeatureProcessor<CloudscapeFeatureProcessor>();
        if (!cloudscapeFeatureProcessor)
        {
            // This can happen when the feature processor is being destroyed.
            return;
        }

        const auto output0ImageAttachment = cloudscapeFeatureProcessor->GetOutput0ImageAttachment();
        // Bind the first attachment
        SetImageAttachmentBinding(0, output0ImageAttachment);
        SetImageAttachmentBinding(1, cloudscapeFeatureProcessor->GetOutput1ImageAttachment());
        const auto traceImageAttachment = cloudscapeFeatureProcessor->GetTraceImageAttachment();
        SetImageAttachmentBinding(2, traceImageAttachment);

        // Один поток на блок 2x2: остальные пиксели заполняет проход репроекции.
        const auto traceSize = traceImageAttachment->GetDescriptor().m_size;
        SetTargetThreadCounts(traceSize.m_width, traceSize.m_height, 1);
    }

    // void CloudscapeComputePass::FrameBeginInternal(FramePrepareParams params)
    // {
    //     AZ::RPI::ComputePass::FrameBeginInternal(params);
    // }


    // void CloudscapeComputePass::SetupFrameGraphDependencies(AZ::RHI::FrameGraphInterface frameGraph)
    // {
    //     AZ::RPI::ComputePass::SetupFrameGraphDependencies(frameGraph);
    // }

    
    void CloudscapeComputePass::CompileResources(const AZ::RHI::FrameGraphCompileContext& context)
    {
        AZ_Assert(m_shaderResourceGroup != nullptr, "CloudscapeComputePass %s has a null shader resource group when calling Compile.", GetPathName().GetCStr());

        m_shaderResourceGroup->SetConstant(m_pixelIndex4x4Index, m_pixelIndex4x4);

        if (m_srgNeedsUpdate && m_shaderConstantData)
        {
            SetCloudDensitySrgConstants(*m_shaderResourceGroup, *m_shaderConstantData);

            const auto minSteps = AZStd::min<uint32_t>(m_shaderConstantData->m_minRayMarchingSteps, m_shaderConstantData->m_maxRayMarchingSteps);
            const auto maxSteps = AZStd::max<uint32_t>(m_shaderConstantData->m_minRayMarchingSteps, m_shaderConstantData->m_maxRayMarchingSteps);
            m_shaderResourceGroup->SetConstant(m_minRayMarchingStepsIndex, minSteps);
            m_shaderResourceGroup->SetConstant(m_maxRayMarchingStepsIndex, maxSteps);

            AZ::Color sunColorAndIntensity = AZ::Color::CreateFromVector3AndFloat(m_shaderConstantData->m_sunColor,
                m_shaderConstantData->GetSunLightIlluminance());
            m_shaderResourceGroup->SetConstant(m_sunColorAndIntensityIndex, sunColorAndIntensity);
            m_shaderResourceGroup->SetConstant(m_sunLightParamsIndex, m_shaderConstantData->m_sunLightParams);

            AZ::Color ambientLightColorAndIntensity = m_shaderConstantData->m_ambientLightColor;
            ambientLightColorAndIntensity.SetA(m_shaderConstantData->m_ambientLightIntensity);
            m_shaderResourceGroup->SetConstant(m_ambientLightColorAndIntensityIndex, ambientLightColorAndIntensity);
            
            m_shaderResourceGroup->SetConstant(m_directionTowardsTheSunIndex, m_shaderConstantData->m_directionTowardsTheSun);

            // The user inputs the data in [m-1], but the shader assumes all the data is computed in Km.
            const float absorptionCoefficient = m_shaderConstantData->m_cloudMaterialProperties.m_absorptionCoefficient * (1000.0f); //* 10.0f);
            const float scatteringCoefficient = m_shaderConstantData->m_cloudMaterialProperties.m_scatteringCoefficient * (1000.0f);// *10.0f);
            m_shaderResourceGroup->SetConstant(m_aCoefIndex, absorptionCoefficient);
            m_shaderResourceGroup->SetConstant(m_sCoefIndex, scatteringCoefficient);
            m_shaderResourceGroup->SetConstant(m_henyeyGreensteinGIndex, m_shaderConstantData->m_cloudMaterialProperties.m_henyeyGreensteinG);
            AZ::Vector3 abc(m_shaderConstantData->m_cloudMaterialProperties.m_multiScatteringA,
                m_shaderConstantData->m_cloudMaterialProperties.m_multiScatteringB,
                m_shaderConstantData->m_cloudMaterialProperties.m_multiScatteringC);
            m_shaderResourceGroup->SetConstant(m_multipleScatteringABCIndex,  abc);

            m_shaderResourceGroup->SetConstant(m_phaseBackLobeGIndex, m_shaderConstantData->m_cloudMaterialProperties.m_phaseBackLobeG);
            m_shaderResourceGroup->SetConstant(m_phaseBackLobeWeightIndex, m_shaderConstantData->m_cloudMaterialProperties.m_phaseBackLobeWeight);
            m_shaderResourceGroup->SetConstant(m_radianceScaleIndex, m_shaderConstantData->m_cloudMaterialProperties.m_radianceScale);
            m_shaderResourceGroup->SetConstant(m_silverLiningIntensityIndex, m_shaderConstantData->m_silverLiningIntensity);
            m_shaderResourceGroup->SetConstant(m_silverLiningSpreadIndex, m_shaderConstantData->m_silverLiningSpread);

            // Радиусы и усиление берут из констант компонента, флаг наличия
            // LUT - из результата поиска прохода в конвейере.
            m_shaderResourceGroup->SetConstant(m_skyLightParamsIndex, AZ::Vector4(
                m_shaderConstantData->m_skyLightParams.GetX(),
                m_shaderConstantData->m_skyLightParams.GetY(),
                m_skyLightValid ? 1.0f : 0.0f,
                m_shaderConstantData->m_skyLightParams.GetW()));
            m_shaderResourceGroup->SetImage(m_skyViewLUTImageIndex, m_skyViewLUT);
            m_shaderResourceGroup->SetImage(m_skyTransmittanceLUTImageIndex, m_skyTransmittanceLUT);

            m_srgNeedsUpdate = false;
        }

        // Сдвиг ветра и окна каскадов меняются каждый кадр: сборка объёма
        // и марш читают одну решётку.
        AZ::RHI::ShaderInputNameIndex windOffsetIndex("m_windOffsetKm");
        m_shaderResourceGroup->SetConstant(windOffsetIndex, m_frame.m_windOffsetKm);
        AZ::RHI::ShaderInputNameIndex cascadeWindowIndex("m_cascadeWindow");
        AZ::RHI::ShaderInputNameIndex cascadeLayoutIndex("m_cascadeLayout");
        for (uint32_t cascade = 0; cascade < CloudVolumeState::CascadeCount; cascade++)
        {
            m_shaderResourceGroup->SetConstant(cascadeWindowIndex, m_frame.m_cascades[cascade].m_window, cascade);
            m_shaderResourceGroup->SetConstant(cascadeLayoutIndex, m_frame.m_cascades[cascade].m_layout, cascade);
        }
        AZ::RHI::ShaderInputNameIndex debugModeIndex("m_debugMode");
        m_shaderResourceGroup->SetConstant(debugModeIndex, static_cast<uint32_t>(r_cloudscapeVolumeMarchDebug));
        AZ::RHI::ShaderInputNameIndex volumeEnabledIndex("m_volumeEnabled");
        m_shaderResourceGroup->SetConstant(volumeEnabledIndex, static_cast<uint32_t>(r_cloudscapeVolumeEnabled));

        AZ::RPI::ComputePass::CompileResources(context);
    }
    

    void CloudscapeComputePass::UpdateShaderConstantData(const CloudscapeShaderConstantData& shaderData)
    {
        // Без текстур шума пасс выключают. Карта погоды необязательна.
        if (!shaderData.m_lowFrequencyNoiseTexture ||
            !shaderData.m_highFrequencyNoiseTexture)
        {
            m_shaderConstantData = nullptr;
            SetEnabled(false);
        }
        else
        {
            m_shaderConstantData = &shaderData;
            m_srgNeedsUpdate = true;
            if (!IsEnabled())
            {
                SetEnabled(true);
            }
        }
    }


    void CloudscapeComputePass::SetSkyLightTextures(const AZ::Data::Instance<AZ::RPI::AttachmentImage>& skyViewLUT,
        const AZ::Data::Instance<AZ::RPI::AttachmentImage>& skyTransmittanceLUT, bool skyLightValid)
    {
        m_skyViewLUT = skyViewLUT;
        m_skyTransmittanceLUT = skyTransmittanceLUT;
        m_skyLightValid = skyLightValid;
        m_srgNeedsUpdate = true;
    }


    void CloudscapeComputePass::UpdateFrameCounter(uint32_t frameCounter)
    {
        m_pixelIndex4x4 = frameCounter % 16;
    }

    void CloudscapeComputePass::SetVolumeFrame(const CloudVolumeFrame& frame)
    {
        m_frame = frame;
    }

    // ComputePass overrides...
    void CloudscapeComputePass::OnShaderReloadedInternal()
    {
        m_srgNeedsUpdate = true;
    }

}   // VolumetricClouds AZ 
