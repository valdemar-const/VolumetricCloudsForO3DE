/*
* Copyright (c) Galib Arrieta (aka lumbermixalot@github, aka galibzon@github).
*
* SPDX-License-Identifier: Apache-2.0 OR MIT
*
*/

#include <AzCore/Console/IConsole.h>
#include <AzCore/Name/NameDictionary.h>

#include <Atom/RHI/DrawPacketBuilder.h>
#include <Atom/RHI.Reflect/InputStreamLayoutBuilder.h>

#include <Atom/RPI.Public/Image/AttachmentImagePool.h>
#include <Atom/RPI.Public/RenderPipeline.h>

#include <Atom/RPI.Public/RPIUtils.h>
#include <Atom/RPI.Reflect/Asset/AssetUtils.h> // FIXME: Try removing

#include <Atom/RPI.Public/Pass/PassFilter.h>
#include <Atom/RPI.Reflect/Pass/PassName.h>
#include <Atom/RPI.Public/Pass/RasterPass.h>
#include <Atom/RPI.Public/Shader/Shader.h>
#include <Atom/RPI.Public/Scene.h>
#include <Atom/RPI.Public/View.h>
#include <Atom/RPI.Public/ViewportContext.h>
#include <Atom/RPI.Public/Image/ImageSystemInterface.h>

#include <Renderer/Passes/CloudscapeComputePass.h>
#include <Renderer/Passes/CloudscapeRasterPass.h>
// #include <Renderer/Passes/DepthBufferCopyPass.h>
#include "CloudscapeFeatureProcessor.h"

namespace VolumetricClouds
{
    AZ_CVAR(bool, r_cloudscapeGpuTiming, false, nullptr, AZ::ConsoleFunctorFlags::Null,
        "Log GPU time of the cloudscape passes every 120 frames.");

    void CloudscapeFeatureProcessor::Reflect(AZ::ReflectContext* context)
    {
        if (auto* serializeContext = azrtti_cast<AZ::SerializeContext*>(context))
        {
            serializeContext
                ->Class<CloudscapeFeatureProcessor, AZ::RPI::FeatureProcessor>()
                ->Version(1);
        }
    }

    /////////////////////////////////////////////////////////////////////////////
    //! AZ::RPI::FeatureProcessor overrides START ...
    void CloudscapeFeatureProcessor::Activate()
    {
        ActivateInternal();
    }

    void CloudscapeFeatureProcessor::Deactivate()
    {
        if (m_cloudscapeComputePass)
        {
            // This is necessary to avoid pesky error messages of invalid attachments when
            // the feature processor is being destroyed.
            m_cloudscapeComputePass->QueueForRemoval();
            m_cloudscapeReprojectionPass->QueueForRemoval();
            m_cloudscapeRenderPass->QueueForRemoval();
            //m_depthBufferCopyPass->QueueForRemoval();
        }

        DisableSceneNotification();
        m_viewportSize = { 0,0 };
    }

    void CloudscapeFeatureProcessor::Simulate(const SimulatePacket&)
    {
        ResizeOutputAttachmentsIfNeeded();
        // Проход SkyAtmosphere создают и удаляют вместе с компонентом неба,
        // поэтому объём ищут повторно; поиск по конвейеру редкий.
        if ((m_frameCounter % 30) == 0)
        {
            UpdateSkyVolumeLUT();
            UpdateSkyLightLUTs();
        }

        if (m_cloudscapeComputePass)
        {
            m_cloudscapeComputePass->UpdateFrameCounter(m_frameCounter);

            const auto& passSrg = m_cloudscapeReprojectionPass->GetShaderResourceGroup();
            const uint32_t pixelIndex4x4 = m_frameCounter % 16;
            passSrg->SetConstant(m_pixelIndex4x4Index, pixelIndex4x4);

            // Компенсация репроекции при перебазировании геоякоря:
            // матрица прошлого кадра построена в прошлых координатах
            // уровня, точку облака возвращают в них вычитанием сдвига
            // кадра. Обычно сдвиг нулевой.
            const AZ::Vector3 worldOffsetKm = m_shaderConstantData
                ? m_shaderConstantData->m_worldOriginOffsetKm
                : AZ::Vector3::CreateZero();
            const AZ::Vector3 originShiftDeltaM = (worldOffsetKm - m_prevWorldOriginOffsetKm) * 1000.0f;
            passSrg->SetConstant(m_originShiftDeltaMIndex, originShiftDeltaM);
            m_prevWorldOriginOffsetKm = worldOffsetKm;

            m_cloudscapeRenderPass->UpdateFrameCounter(m_frameCounter);

            LogGpuTiming();
            
            m_frameCounter++;
        }
    }

    void CloudscapeFeatureProcessor::LogGpuTiming()
    {
        AZ::RPI::Pass* passes[] = { m_cloudscapeComputePass, m_cloudscapeReprojectionPass, m_cloudscapeRenderPass };
        for (AZ::RPI::Pass* pass : passes)
        {
            if (pass->IsTimestampQueryEnabled() != static_cast<bool>(r_cloudscapeGpuTiming))
            {
                pass->SetTimestampQueryEnabled(r_cloudscapeGpuTiming);
            }
        }
        if (!r_cloudscapeGpuTiming || (m_frameCounter % 120) != 0)
        {
            return;
        }
        auto toMs = [](AZ::RPI::Pass* pass) { return pass->GetLatestTimestampResult().GetDurationInNanoseconds() * 1.0e-6; };
        // AZ_Printf пишет в Game.log лаунчера; AZ_Info новый логгер в лаунчере
        // отфильтровывает, и замеры терялись.
        AZ_Printf("Cloudscape", "GPU ms: march %.3f, reprojection %.3f, raster %.3f\n",
            toMs(m_cloudscapeComputePass), toMs(m_cloudscapeReprojectionPass), toMs(m_cloudscapeRenderPass));
    }

    void CloudscapeFeatureProcessor::AddRenderPasses([[maybe_unused]] AZ::RPI::RenderPipeline* renderPipeline)
    {
        // Get the pass requests to create passes from the asset
        AddPassRequestToRenderPipeline(renderPipeline, "Passes/CloudscapeComputePassRequest.azasset", "DepthPrePass", false /*before*/);
        // Hold a reference to the compute pass
        {
            const auto passName = AZ::Name("CloudscapeComputePass");
            AZ::RPI::PassFilter passFilter = AZ::RPI::PassFilter::CreateWithPassName(passName, renderPipeline);
            AZ::RPI::Pass* existingPass = AZ::RPI::PassSystemInterface::Get()->FindFirstPass(passFilter);
            m_cloudscapeComputePass = azrtti_cast<CloudscapeComputePass*>(existingPass);
            if (!m_cloudscapeComputePass)
            {
                AZ_Error(LogName, false, "%s Failed to find as RenderPass: %s", __FUNCTION__, passName.GetCStr());
                return;
            }

            if (m_shaderConstantData)
            {
                m_cloudscapeComputePass->UpdateShaderConstantData(*m_shaderConstantData);
            }
        }

        AddPassRequestToRenderPipeline(renderPipeline, "Passes/CloudscapeReprojectionComputePassRequest.azasset", "MotionVectorPass", false /*before*/);
        // Hold a reference to the compute pass
        {
            const auto passName = AZ::Name("CloudscapeReprojectionComputePass");
            AZ::RPI::PassFilter passFilter = AZ::RPI::PassFilter::CreateWithPassName(passName, renderPipeline);
            AZ::RPI::Pass* existingPass = AZ::RPI::PassSystemInterface::Get()->FindFirstPass(passFilter);
            m_cloudscapeReprojectionPass = azrtti_cast<AZ::RPI::ComputePass*>(existingPass);
            if (!m_cloudscapeReprojectionPass)
            {
                AZ_Error(LogName, false, "%s Failed to find as RenderPass: %s", __FUNCTION__, passName.GetCStr());
                return;
            }
            m_cloudscapeReprojectionPass->SetTargetThreadCounts(m_viewportSize.m_width, m_viewportSize.m_height, 1);
        }


        AddPassRequestToRenderPipeline(renderPipeline, "Passes/CloudscapeRasterPassRequest.azasset", "TransparentPass", true /*before*/);
        // Hold a reference to the render pass
        {
            const auto passName = AZ::Name("CloudscapeRasterPass");
            AZ::RPI::PassFilter passFilter = AZ::RPI::PassFilter::CreateWithPassName(passName, renderPipeline);
            AZ::RPI::Pass* existingPass = AZ::RPI::PassSystemInterface::Get()->FindFirstPass(passFilter);
            m_cloudscapeRenderPass = azrtti_cast<CloudscapeRasterPass*>(existingPass);
            if (!m_cloudscapeRenderPass)
            {
                AZ_Error(LogName, false, "%s Failed to find as RenderPass: %s", __FUNCTION__, passName.GetCStr());
                return;
            }
        }

    }

    //! AZ::RPI::FeatureProcessor overrides END ...
    /////////////////////////////////////////////////////////////////////////////


    /////////////////////////////////////////////////////////////////////
    //! Functions called by CloudscapeComponentController START
    void CloudscapeFeatureProcessor::UpdateShaderConstantData(const CloudscapeShaderConstantData& shaderData)
    {
        m_shaderConstantData = &shaderData;
        if (m_cloudscapeComputePass)
        {
            m_cloudscapeComputePass->UpdateShaderConstantData(shaderData);
        }
    }

    //! Functions called by CloudscapeComponentController END
    /////////////////////////////////////////////////////////////////////


    void CloudscapeFeatureProcessor::ActivateInternal()
    {
        auto viewportContextInterface = AZ::Interface<AZ::RPI::ViewportContextRequestsInterface>::Get();
        auto viewportContext = viewportContextInterface->GetViewportContextByScene(GetParentScene());
        m_viewportSize = viewportContext->GetViewportSize();

        CreateOutputAttachments();

        AZ::RHI::ImageDescriptor fallbackDesc = AZ::RHI::ImageDescriptor::Create3D(
            AZ::RHI::ImageBindFlags::ShaderReadWrite, 1, 1, 1, AZ::RHI::Format::R16G16B16A16_FLOAT);
        AZ::RHI::ClearValue fallbackClear = AZ::RHI::ClearValue::CreateVector4Float(0, 0, 0, 0);
        m_skyVolumeFallback = AZ::RPI::AttachmentImage::Create(*AZ::RPI::ImageSystemInterface::Get()->GetSystemAttachmentPool(),
            fallbackDesc, AZ::Name(AZStd::string::format("CloudscapeSkyVolumeFallback_%p", static_cast<void*>(this))), &fallbackClear, nullptr);
        UpdateSkyVolumeLUT();

        // Заглушки света неба: чёрное небо (ambient остаётся константой)
        // и белая трансмиссия (солнце не меняется).
        {
            const AZ::RHI::ImageDescriptor blackDesc = AZ::RHI::ImageDescriptor::Create2D(
                AZ::RHI::ImageBindFlags::ShaderRead, 1, 1, AZ::RHI::Format::R16G16B16A16_FLOAT);
            const AZ::RHI::ClearValue blackClear = AZ::RHI::ClearValue::CreateVector4Float(0, 0, 0, 0);
            m_skyViewLUTFallback = AZ::RPI::AttachmentImage::Create(*AZ::RPI::ImageSystemInterface::Get()->GetSystemAttachmentPool(),
                blackDesc, AZ::Name(AZStd::string::format("CloudscapeSkyViewFallback_%p", static_cast<void*>(this))), &blackClear, nullptr);
            const AZ::RHI::ClearValue whiteClear = AZ::RHI::ClearValue::CreateVector4Float(1, 1, 1, 1);
            m_skyTransmittanceLUTFallback = AZ::RPI::AttachmentImage::Create(*AZ::RPI::ImageSystemInterface::Get()->GetSystemAttachmentPool(),
                blackDesc, AZ::Name(AZStd::string::format("CloudscapeSkyTransmittanceFallback_%p", static_cast<void*>(this))), &whiteClear, nullptr);
        }
        UpdateSkyLightLUTs();

        DisableSceneNotification();
        EnableSceneNotification();
    }

    void CloudscapeFeatureProcessor::CreateOutputAttachments()
    {
        const AZStd::string name0 = AZStd::string::format("CloudscapeOutput0_%u", m_attachmentGeneration);
        const AZStd::string name1 = AZStd::string::format("CloudscapeOutput1_%u", m_attachmentGeneration);
        m_cloudOutput0 = CreateCloudscapeOutputAttachment(AZ::Name(name0), m_viewportSize, AZ::RHI::Format::R16G16B16A16_FLOAT);
        AZ_Assert(!!m_cloudOutput0, "Failed to create %s", name0.c_str());
        m_cloudOutput1 = CreateCloudscapeOutputAttachment(AZ::Name(name1), m_viewportSize, AZ::RHI::Format::R16G16B16A16_FLOAT);
        AZ_Assert(!!m_cloudOutput1, "Failed to create %s", name1.c_str());

        // Цвет и глубины упакованы в half: CloudscapeCommon.azsli PackCloudTrace.
        const AZStd::string traceName = AZStd::string::format("CloudscapeTrace_%u", m_attachmentGeneration);
        const AzFramework::WindowSize traceSize{ (m_viewportSize.m_width + 1) / 2, (m_viewportSize.m_height + 1) / 2 };
        m_cloudTrace = CreateCloudscapeOutputAttachment(AZ::Name(traceName), traceSize, AZ::RHI::Format::R32G32B32A32_UINT);
        AZ_Assert(!!m_cloudTrace, "Failed to create %s", traceName.c_str());
    }

    void CloudscapeFeatureProcessor::UpdateSkyVolumeLUT()
    {
        AZ::Data::Instance<AZ::RPI::AttachmentImage> skyVolume;
        AZ::RPI::PassFilter passFilter = AZ::RPI::PassFilter::CreateWithTemplateName(AZ::Name("SkyAtmosphereTemplate"), GetParentScene());
        AZ::RPI::PassSystemInterface::Get()->ForEachPass(passFilter, [&skyVolume](AZ::RPI::Pass* pass) -> AZ::RPI::PassFilterExecutionFlow
            {
                if (!pass->IsEnabled())
                {
                    return AZ::RPI::PassFilterExecutionFlow::ContinueVisitingPasses;
                }
                const AZ::Name imageName(AZ::RPI::ConcatPassString(pass->GetPathName(), AZ::Name("SkyVolumeLUTImageAttachment")));
                skyVolume = AZ::RPI::AttachmentImage::FindByUniqueName(imageName);
                return skyVolume ? AZ::RPI::PassFilterExecutionFlow::StopVisitingPasses : AZ::RPI::PassFilterExecutionFlow::ContinueVisitingPasses;
            });

        if (skyVolume == m_skyVolumeLUT)
        {
            return;
        }
        m_skyVolumeLUT = skyVolume;
        if (m_cloudscapeRenderPass)
        {
            m_cloudscapeRenderPass->QueueForBuildAndInitialization();
        }
    }

    void CloudscapeFeatureProcessor::UpdateSkyLightLUTs()
    {
        // LUT - импортированный образ выходного слота дочернего прохода
        // гема SkyAtmosphere. Образ берут у самого прохода, а не по имени:
        // имена образа зависят от пути прохода в конвейере.
        auto findLut = [this](const char* templateName, const char* outputSlotName) ->
            AZ::Data::Instance<AZ::RPI::AttachmentImage>
        {
            AZ::Data::Instance<AZ::RPI::AttachmentImage> result;
            AZ::RPI::PassFilter passFilter = AZ::RPI::PassFilter::CreateWithTemplateName(AZ::Name(templateName), GetParentScene());
            AZ::RPI::PassSystemInterface::Get()->ForEachPass(passFilter, [&result, outputSlotName](AZ::RPI::Pass* pass) -> AZ::RPI::PassFilterExecutionFlow
                {
                    if (!pass->IsEnabled())
                    {
                        return AZ::RPI::PassFilterExecutionFlow::ContinueVisitingPasses;
                    }
                    const auto binding = pass->FindAttachmentBinding(AZ::Name(outputSlotName));
                    const auto attachment = binding ? binding->GetAttachment() : nullptr;
                    if (attachment && attachment->m_importedResource)
                    {
                        auto image = azrtti_cast<AZ::RPI::AttachmentImage*>(attachment->m_importedResource.get());
                        if (image)
                        {
                            result = image;
                            return AZ::RPI::PassFilterExecutionFlow::StopVisitingPasses;
                        }
                    }
                    return AZ::RPI::PassFilterExecutionFlow::ContinueVisitingPasses;
                });
            return result;
        };

        auto skyView = findLut("SkyViewLUTTemplate", "SkyViewLUTOutput");
        auto skyTransmittance = findLut("SkyTransmittanceLUTTemplate", "SkyTransmittanceLUTOutput");
        if (!skyTransmittance)
        {
            // Выход трансмиссии соединён со входами соседних проходов;
            // образ доступен и через входной слот.
            skyTransmittance = findLut("SkyViewLUTTemplate", "SkyTransmittanceLUTInput");
        }
        if (!skyTransmittance)
        {
            skyTransmittance = findLut("SkyVolumeLUTTemplate", "SkyTransmittanceLUTInput");
        }

        if (skyView == m_skyViewLUT && skyTransmittance == m_skyTransmittanceLUT)
        {
            return;
        }
        AZ_Info(LogName, "Sky light LUTs: view %s, transmittance %s",
            skyView ? "found" : "missing",
            skyTransmittance ? "found" : "missing");
        m_skyViewLUT = skyView;
        m_skyTransmittanceLUT = skyTransmittance;
        if (m_cloudscapeComputePass)
        {
            m_cloudscapeComputePass->SetSkyLightTextures(
                skyView ? skyView : m_skyViewLUTFallback,
                skyTransmittance ? skyTransmittance : m_skyTransmittanceLUTFallback,
                skyView && skyTransmittance);
        }
    }

    void CloudscapeFeatureProcessor::ResizeOutputAttachmentsIfNeeded()
    {
        auto viewportContextInterface = AZ::Interface<AZ::RPI::ViewportContextRequestsInterface>::Get();
        auto viewportContext = viewportContextInterface ? viewportContextInterface->GetViewportContextByScene(GetParentScene()) : nullptr;
        if (!viewportContext)
        {
            return;
        }

        const AzFramework::WindowSize size = viewportContext->GetViewportSize();
        if (size.m_width == 0 || size.m_height == 0 ||
            (size.m_width == m_viewportSize.m_width && size.m_height == m_viewportSize.m_height))
        {
            return;
        }

        m_viewportSize = size;
        ++m_attachmentGeneration;
        CreateOutputAttachments();

        // Привязку текстур к слотам выполняет BuildInternal вычислительного
        // прохода; остальные проходы получают текстуры через соединения слотов.
        if (m_cloudscapeComputePass)
        {
            m_cloudscapeComputePass->QueueForBuildAndInitialization();
        }
        if (m_cloudscapeReprojectionPass)
        {
            m_cloudscapeReprojectionPass->SetTargetThreadCounts(m_viewportSize.m_width, m_viewportSize.m_height, 1);
            m_cloudscapeReprojectionPass->QueueForBuildAndInitialization();
        }
        if (m_cloudscapeRenderPass)
        {
            m_cloudscapeRenderPass->QueueForBuildAndInitialization();
        }
    }


    AZ::Data::Instance<AZ::RPI::AttachmentImage> CloudscapeFeatureProcessor::CreateCloudscapeOutputAttachment(const AZ::Name& attachmentName
        , const AzFramework::WindowSize attachmentSize, AZ::RHI::Format format) const
    {
        // Яркость освещённого солнцем облака превышает 1.0; формат UNORM
        // обрезает её и даёт полосы на градиентах.
        AZ::RHI::ImageDescriptor imageDesc = AZ::RHI::ImageDescriptor::Create2D(
            AZ::RHI::ImageBindFlags::ShaderReadWrite, attachmentSize.m_width, attachmentSize.m_height, format);
        AZ::RHI::ClearValue clearValue = AZ::RHI::ClearValue::CreateVector4Float(0, 0, 0, 0);
        AZ::Data::Instance<AZ::RPI::AttachmentImagePool> pool = AZ::RPI::ImageSystemInterface::Get()->GetSystemAttachmentPool();
        return AZ::RPI::AttachmentImage::Create(*pool.get(), imageDesc, attachmentName, &clearValue, nullptr);
    }

} // namespace VolumetricClouds
