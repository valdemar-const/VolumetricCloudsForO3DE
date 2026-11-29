/*
* Copyright (c) Galib Arrieta (aka lumbermixalot@github, aka galibzon@github).
*
* SPDX-License-Identifier: Apache-2.0 OR MIT
*
*/

#include <AzCore/Console/IConsole.h>
#include <AzCore/std/algorithm.h>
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
#include <Renderer/Passes/CloudVolumeBuildPass.h>
// #include <Renderer/Passes/DepthBufferCopyPass.h>
#include "CloudscapeFeatureProcessor.h"

namespace VolumetricClouds
{
    AZ_CVAR(bool, r_cloudscapeGpuTiming, false, nullptr, AZ::ConsoleFunctorFlags::Null,
        "Log GPU time of the cloudscape passes every 120 frames.");
    // Бюджет полной перестройки объёма на кадр, вокселей. Отсчёт плотности
    // стоит около 2 нс: 0.4 млн вокселей по восемь отсчётов - около 6 мс.
    // Первый каскад целиком - 16.8 млн вокселей.
    AZ_CVAR(uint32_t, r_cloudscapeVolumeVoxelsPerFrame, 400000, nullptr, AZ::ConsoleFunctorFlags::Null,
        "Max voxels rebuilt per frame when the cloud density volume changes.");
    AZ_CVAR(bool, r_cloudscapeVolumeDebug, false, nullptr, AZ::ConsoleFunctorFlags::Null,
        "Log the cloud density volume windows every 120 frames.");
    // Значение 1 перестраивает объём целиком и сбрасывается обратно в 0.
    AZ_CVAR(bool, r_cloudscapeVolumeRebuild, false, nullptr, AZ::ConsoleFunctorFlags::Null,
        "Set to 1 to rebuild the whole cloud density volume.");
    // Стенд равномерного полёта: камера идёт с постоянной скоростью по
    // направлению от начала кадра. Внешние вызовы камеры дают до пятой
    // части кадров длиннее 17.5 мс даже в покое, и замер движения теряет
    // смысл.
    AZ_CVAR(bool, r_cloudscapeFlyTest, false, nullptr, AZ::ConsoleFunctorFlags::Null,
        "Fly the camera at a constant speed for frame time measurement.");
    AZ_CVAR(float, r_cloudscapeFlySpeedKmh, 7200.0f, nullptr, AZ::ConsoleFunctorFlags::Null,
        "Speed of r_cloudscapeFlyTest, kilometres per hour.");
    AZ_CVAR(AZ::Vector3, r_cloudscapeFlyDirection, AZ::Vector3(1.0f, 0.0f, 0.0f), nullptr, AZ::ConsoleFunctorFlags::Null,
        "Direction of r_cloudscapeFlyTest in world coordinates.");
    // Стартовое положение и направление взгляда камеры стенда, метры.
    // Ненулевой вектор положения задаёт старт: камера смотрит из
    // r_cloudscapeFlyViewPosition в сторону r_cloudscapeFlyViewDirection.
    AZ_CVAR(AZ::Vector3, r_cloudscapeFlyViewPosition, AZ::Vector3::CreateZero(), nullptr, AZ::ConsoleFunctorFlags::Null,
        "Start camera position of r_cloudscapeFlyTest, metres. Zero keeps the level camera.");
    AZ_CVAR(AZ::Vector3, r_cloudscapeFlyViewDirection, AZ::Vector3(0.0f, 1.0f, 0.0f), nullptr, AZ::ConsoleFunctorFlags::Null,
        "Start view direction of r_cloudscapeFlyTest.");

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
            if (m_cloudVolumeBuildPass)
            {
                m_cloudVolumeBuildPass->QueueForRemoval();
            }
            //m_depthBufferCopyPass->QueueForRemoval();
        }

        DisableSceneNotification();
        m_viewportSize = { 0,0 };
        m_cloudVolumeBuildPass = nullptr;
        m_cloudscapeComputePass = nullptr;
        m_cloudscapeRenderPass = nullptr;
        m_cloudscapeReprojectionPass = nullptr;
        m_densityVolume = nullptr;
        m_occupancyVolume = nullptr;
    }

    void CloudscapeFeatureProcessor::Simulate(const SimulatePacket&)
    {
        TrackFrameTime();
        ResizeOutputAttachmentsIfNeeded();
        UpdateCloudVolume();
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

    void CloudscapeFeatureProcessor::TrackFrameTime()
    {
        const auto now = AZStd::chrono::steady_clock::now();
        // Первый кадр после паузы редактора в замер не входит.
        const float deltaMs = AZStd::chrono::duration_cast<AZStd::chrono::duration<float, AZStd::milli>>(now - m_lastFrameTime).count();
        m_lastFrameTime = now;
        m_maxFrameMs = AZStd::max(m_maxFrameMs, deltaMs);
        m_framesOver17Ms += deltaMs > 17.5f ? 1u : 0u;
        m_framesOver25Ms += deltaMs > 25.0f ? 1u : 0u;
        m_framesOver50Ms += deltaMs > 50.0f ? 1u : 0u;
        if (r_cloudscapeVolumeDebug && (m_frameCounter % 120) == 0)
        {
            AZ_Info(LogName, "Frame ms: max %.1f, over 17.5 ms: %u, over 25 ms: %u, over 50 ms: %u\n",
                m_maxFrameMs, m_framesOver17Ms, m_framesOver25Ms, m_framesOver50Ms);
            m_maxFrameMs = 0.0f;
            m_framesOver17Ms = 0;
            m_framesOver25Ms = 0;
            m_framesOver50Ms = 0;
        }
    }

    void CloudscapeFeatureProcessor::LogGpuTiming()
    {
        AZ::RPI::Pass* passes[] = { m_cloudVolumeBuildPass, m_cloudscapeComputePass, m_cloudscapeReprojectionPass, m_cloudscapeRenderPass };
        for (AZ::RPI::Pass* pass : passes)
        {
            if (!pass)
            {
                continue;
            }
            if (pass->IsTimestampQueryEnabled() != static_cast<bool>(r_cloudscapeGpuTiming))
            {
                pass->SetTimestampQueryEnabled(r_cloudscapeGpuTiming);
            }
        }
        if (!r_cloudscapeGpuTiming)
        {
            return;
        }
        auto toMs = [](AZ::RPI::Pass* pass) { return pass ? pass->GetLatestTimestampResult().GetDurationInNanoseconds() * 1.0e-6 : 0.0; };
        // Перестройка объёма длится десятки кадров и не попадает в печать
        // раз в 120 кадров: накапливают максимум между печатями.
        m_maxVolumeMs = AZStd::max(m_maxVolumeMs, toMs(m_cloudVolumeBuildPass));
        m_maxMarchMs = AZStd::max(m_maxMarchMs, toMs(m_cloudscapeComputePass));
        if ((m_frameCounter % 120) != 0)
        {
            return;
        }
        // Замеры пишут через AZ_Info: AZ_Printf лаунчер не пишет в Game.log.
        AZ_Info(LogName, "GPU ms: volume %.3f (max %.3f), march %.3f (max %.3f), reprojection %.3f, raster %.3f\n",
            toMs(m_cloudVolumeBuildPass), m_maxVolumeMs, toMs(m_cloudscapeComputePass), m_maxMarchMs,
            toMs(m_cloudscapeReprojectionPass), toMs(m_cloudscapeRenderPass));
        m_maxVolumeMs = 0.0;
        m_maxMarchMs = 0.0;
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

        // Сборка объёма идёт до марша: марш читает каскады текущего кадра.
        AddPassRequestToRenderPipeline(renderPipeline, "Passes/CloudVolumeBuildPassRequest.azasset", "CloudscapeComputePass", true /*before*/);
        {
            const auto passName = AZ::Name("CloudVolumeBuildPass");
            AZ::RPI::PassFilter passFilter = AZ::RPI::PassFilter::CreateWithPassName(passName, renderPipeline);
            AZ::RPI::Pass* existingPass = AZ::RPI::PassSystemInterface::Get()->FindFirstPass(passFilter);
            m_cloudVolumeBuildPass = azrtti_cast<CloudVolumeBuildPass*>(existingPass);
            if (!m_cloudVolumeBuildPass)
            {
                AZ_Error(LogName, false, "%s Failed to find as RenderPass: %s", __FUNCTION__, passName.GetCStr());
                return;
            }
            m_lastVolumeUpdateTime = AZStd::chrono::steady_clock::now();
            if (m_shaderConstantData)
            {
                m_cloudVolumeBuildPass->UpdateShaderConstantData(*m_shaderConstantData);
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
        // Параметры плотности сравнивают с прошлой копией: объект
        // контроллера изменяют до вызова, и сравнение по указателю
        // ничего не даст. Параметры света и солнца плотность не меняют.
        const bool densityChanged = !m_hasVolumeDensityData
            || !IsDensityDataEqual(m_volumeDensityData, shaderData);
        m_volumeDensityData = shaderData;
        m_hasVolumeDensityData = true;
        m_shaderConstantData = &shaderData;

        float slabBaseKm = 0.0f;
        float slabThicknessKm = 1.0f;
        shaderData.GetEffectiveSlab(slabBaseKm, slabThicknessKm);
        m_volumeState.SetSlab(slabBaseKm, slabThicknessKm);
        m_volumeState.SetWindVector(NormalizeWindDirection(shaderData.m_windDirection) * shaderData.m_windSpeedKmPerSec);
        if (densityChanged)
        {
            m_volumeState.RequestFullRebuild();
        }

        if (m_cloudscapeComputePass)
        {
            m_cloudscapeComputePass->UpdateShaderConstantData(shaderData);
        }
        if (m_cloudVolumeBuildPass)
        {
            m_cloudVolumeBuildPass->UpdateShaderConstantData(shaderData);
        }
    }

    bool CloudscapeFeatureProcessor::IsDensityDataEqual(const CloudscapeShaderConstantData& a, const CloudscapeShaderConstantData& b)
    {
        const bool close = AZ::IsClose(a.m_uvwScale, b.m_uvwScale, 1e-5f)
            && AZ::IsClose(a.m_planetRadiusKm, b.m_planetRadiusKm, 1e-4f)
            && AZ::IsClose(a.m_cloudTopOffsetKm, b.m_cloudTopOffsetKm, 1e-5f)
            && AZ::IsClose(a.m_cloudEdgeSharpness, b.m_cloudEdgeSharpness, 1e-5f)
            && AZ::IsClose(a.m_cloudEdgeDensityPower, b.m_cloudEdgeDensityPower, 1e-5f)
            && AZ::IsClose(a.m_overcastStartOktas, b.m_overcastStartOktas, 1e-5f)
            && AZ::IsClose(a.m_overcastCurve, b.m_overcastCurve, 1e-5f)
            && AZ::IsClose(a.m_overcastPatchContrast, b.m_overcastPatchContrast, 1e-5f)
            && AZ::IsClose(a.m_overcastRelief, b.m_overcastRelief, 1e-5f)
            && AZ::IsClose(a.m_weatherMapSizeKm, b.m_weatherMapSizeKm, 1e-4f)
            // Ослабление входит в непрозрачность колонок карты дальних облаков.
            && AZ::IsClose(a.m_cloudMaterialProperties.m_absorptionCoefficient, b.m_cloudMaterialProperties.m_absorptionCoefficient, 1e-7f)
            && AZ::IsClose(a.m_cloudMaterialProperties.m_scatteringCoefficient, b.m_cloudMaterialProperties.m_scatteringCoefficient, 1e-7f);
        return close
            && a.m_clampedMipLevels == b.m_clampedMipLevels
            && a.m_stratus == b.m_stratus
            && a.m_stratocumulus == b.m_stratocumulus
            && a.m_cumulus == b.m_cumulus
            && a.m_altocumulus == b.m_altocumulus
            && a.m_lowFrequencyNoiseTexture == b.m_lowFrequencyNoiseTexture
            && a.m_highFrequencyNoiseTexture == b.m_highFrequencyNoiseTexture
            && a.m_weatherMap == b.m_weatherMap;
    }
    //! Functions called by CloudscapeComponentController END
    /////////////////////////////////////////////////////////////////////


    void CloudscapeFeatureProcessor::ActivateInternal()
    {
        auto viewportContextInterface = AZ::Interface<AZ::RPI::ViewportContextRequestsInterface>::Get();
        auto viewportContext = viewportContextInterface->GetViewportContextByScene(GetParentScene());
        m_viewportSize = viewportContext->GetViewportSize();

        CreateOutputAttachments();
        CreateDensityVolume();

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

    void CloudscapeFeatureProcessor::CreateDensityVolume()
    {
        AZ::RHI::ImageDescriptor descriptor = AZ::RHI::ImageDescriptor::Create3D(
            AZ::RHI::ImageBindFlags::ShaderReadWrite, CloudVolumeState::GridSize, CloudVolumeState::GridSize,
            CloudVolumeState::TotalSlices, AZ::RHI::Format::R16_FLOAT);
        AZ::RHI::ClearValue clearValue = AZ::RHI::ClearValue::CreateVector4Float(0, 0, 0, 0);
        m_densityVolume = AZ::RPI::AttachmentImage::Create(*AZ::RPI::ImageSystemInterface::Get()->GetSystemAttachmentPool(),
            descriptor, AZ::Name(AZStd::string::format("CloudscapeDensityVolume_%p", static_cast<void*>(this))), &clearValue, nullptr);
        AZ_Assert(!!m_densityVolume, "Failed to create the cloudscape density volume");
        m_hasVolumeDensityData = false;

        AZ::RHI::ImageDescriptor occupancyDescriptor = AZ::RHI::ImageDescriptor::Create3D(
            AZ::RHI::ImageBindFlags::ShaderReadWrite, CloudVolumeState::CoarseGridSize, CloudVolumeState::CoarseGridSize,
            CloudVolumeState::CoarseSliceCount, AZ::RHI::Format::R16_FLOAT);
        m_occupancyVolume = AZ::RPI::AttachmentImage::Create(*AZ::RPI::ImageSystemInterface::Get()->GetSystemAttachmentPool(),
            occupancyDescriptor, AZ::Name(AZStd::string::format("CloudscapeOccupancyVolume_%p", static_cast<void*>(this))), &clearValue, nullptr);
        AZ_Assert(!!m_occupancyVolume, "Failed to create the cloudscape occupancy volume");
    }

    void CloudscapeFeatureProcessor::UpdateCloudVolume()
    {
        if (!m_cloudVolumeBuildPass || !m_cloudscapeComputePass)
        {
            return;
        }
        auto viewportContextInterface = AZ::Interface<AZ::RPI::ViewportContextRequestsInterface>::Get();
        auto viewportContext = viewportContextInterface ? viewportContextInterface->GetViewportContextByScene(GetParentScene()) : nullptr;
        if (!viewportContext)
        {
            return;
        }

        // Камера - в мировых (ENU) координатах, как и решётка объёма.
        const AZ::Vector3 worldOriginOffsetKm = m_shaderConstantData
            ? m_shaderConstantData->m_worldOriginOffsetKm
            : AZ::Vector3::CreateZero();
        const AZ::Vector3 cameraPositionKm = (viewportContext->GetCameraTransform().GetTranslation() - worldOriginOffsetKm * 1000.0f) * 0.001f;

        const auto now = AZStd::chrono::steady_clock::now();
        const float deltaTimeSec = AZStd::clamp(
            AZStd::chrono::duration_cast<AZStd::chrono::duration<float>>(now - m_lastVolumeUpdateTime).count(), 0.0f, 0.5f);
        m_lastVolumeUpdateTime = now;

        if (r_cloudscapeFlyTest)
        {
            // Старт из заданного положения: один раз. Направление полёта
            // при нулевом векторе берут из направления взгляда.
            AZ::Vector3 direction = r_cloudscapeFlyDirection;
            if (!m_flyTestStarted)
            {
                m_flyTestStarted = true;
                const AZ::Vector3 startPosition = r_cloudscapeFlyViewPosition;
                if (!startPosition.IsClose(AZ::Vector3::CreateZero(), 0.01f))
                {
                    const AZ::Vector3 viewDirection = r_cloudscapeFlyViewDirection;
                    const AZ::Transform view = AZ::Transform::CreateLookAt(
                        startPosition, startPosition + viewDirection.GetNormalizedSafe(), AZ::Transform::Axis::YNegative);
                    viewportContext->SetCameraTransform(view);
                }
                if (direction.IsClose(AZ::Vector3::CreateZero(), 0.01f))
                {
                    direction = r_cloudscapeFlyViewDirection;
                }
            }
            // Камеру двигают после чтения позиции: окно объёма сдвигается
            // на кадр позже камеры, как при полёте игрока.
            const float speedKmPerSec = r_cloudscapeFlySpeedKmh / 3600.0f;
            const AZ::Vector3 deltaKm = direction.GetNormalizedSafe() * (speedKmPerSec * deltaTimeSec);
            AZ::Transform cameraTransform = viewportContext->GetCameraTransform();
            cameraTransform.SetTranslation(cameraTransform.GetTranslation() + deltaKm * 1000.0f);
            viewportContext->SetCameraTransform(cameraTransform);
        }

        if (r_cloudscapeVolumeRebuild)
        {
            m_volumeState.RequestFullRebuild();
            r_cloudscapeVolumeRebuild = false;
        }
        // Перестройку начинают после первого исполнения прохода: пока
        // конвейер компилируется, диспетчер пропускает его команды.
        if (!m_cloudVolumeBuildPass->IsPipelineReady())
        {
            m_volumeState.RequestFullRebuild();
        }

        m_volumeState.Update(cameraPositionKm, deltaTimeSec, r_cloudscapeVolumeVoxelsPerFrame, m_volumeFrame);
        m_cloudVolumeBuildPass->UpdateFrame(m_volumeFrame);
        m_cloudscapeComputePass->SetVolumeFrame(m_volumeFrame);

        if (r_cloudscapeVolumeDebug && (m_frameCounter % 120) == 0)
        {
            const CloudVolumeCascadeFrame& first = m_volumeFrame.m_cascades[0];
            const CloudVolumeCascadeFrame& last = m_volumeFrame.m_cascades[3];
            AZStd::string active;
            for (uint32_t index = 0; index < CloudVolumeState::CascadeCount; index++)
            {
                const CloudVolumeCascadeFrame& cascade = m_volumeFrame.m_cascades[index];
                if (cascade.m_rectA.GetZ() > 0.0f || cascade.m_rectB.GetZ() > 0.0f)
                {
                    active += AZStd::string::format("%u ", index);
                }
            }
            AZ_Info(LogName, "Volume: cascades with work: %s\n", active.c_str());
            AZ_Info(LogName, "Volume: dispatch %ux%u at (%u,%u), wind (%.3f %.3f %.3f) km, camera (%.1f %.1f) km\n",
                m_volumeFrame.m_dispatchWidth, m_volumeFrame.m_dispatchHeight, m_volumeFrame.m_dispatchX0, m_volumeFrame.m_dispatchY0,
                m_volumeFrame.m_windOffsetKm.GetX(), m_volumeFrame.m_windOffsetKm.GetY(), m_volumeFrame.m_windOffsetKm.GetZ(),
                cameraPositionKm.GetX(), cameraPositionKm.GetY());
            AZ_Info(LogName, "Volume: cascade0 window (%.0f %.0f) voxel %.4f km, rectA (%.0f %.0f %.0f %.0f), rectB (%.0f %.0f %.0f %.0f)\n",
                first.m_window.GetX(), first.m_window.GetY(), first.m_window.GetZ(),
                first.m_rectA.GetX(), first.m_rectA.GetY(), first.m_rectA.GetZ(), first.m_rectA.GetW(),
                first.m_rectB.GetX(), first.m_rectB.GetY(), first.m_rectB.GetZ(), first.m_rectB.GetW());
            AZ_Info(LogName, "Volume: cascade3 window (%.0f %.0f) voxel %.3f km, layout (%.0f %.0f %.2f %.3f)\n",
                last.m_window.GetX(), last.m_window.GetY(), last.m_window.GetZ(),
                last.m_layout.GetX(), last.m_layout.GetY(), last.m_layout.GetZ(), last.m_layout.GetW());
        }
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
