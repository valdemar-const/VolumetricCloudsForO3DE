/*
 * Copyright (c) Galib Arrieta (aka lumbermixalot@github, aka galibzon@github).
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#include <Atom/RPI.Public/RenderPipeline.h>
#include <Atom/RPI.Public/Scene.h>

#include <Atom/RHI/DevicePipelineState.h>
#include <Atom/RHI/FrameGraphExecuteContext.h>
#include <Atom/RHI/PipelineState.h>

#include <AzCore/Console/IConsole.h>

#include <Renderer/CloudscapeFeatureProcessor.h>
#include "CloudVolumeBuildPass.h"

namespace VolumetricClouds
{
    // Значение, которое проход сборки пишет в воксель вместо плотности:
    // код зонда (см. m_debugMode в CloudVolumeBuildCS.azsl).
    AZ_CVAR(uint32_t, r_cloudscapeVolumeBuildDebug, 0, nullptr, AZ::ConsoleFunctorFlags::Null,
        "Debug probe written into the cloud density volume: 0 density, 1 constant, 2 cover, 3 weather influence, 4 noise scale, 5 shape noise, 6 height fraction, 7 weather cover.");

    AZ::RPI::Ptr<CloudVolumeBuildPass> CloudVolumeBuildPass::Create(const AZ::RPI::PassDescriptor& descriptor)
    {
        return aznew CloudVolumeBuildPass(descriptor);
    }

    CloudVolumeBuildPass::CloudVolumeBuildPass(const AZ::RPI::PassDescriptor& descriptor)
        : AZ::RPI::ComputePass(descriptor)
    {
    }

    void CloudVolumeBuildPass::InitializeInternal()
    {
        AZ::RPI::ComputePass::InitializeInternal();
        m_srgNeedsUpdate = (m_shaderConstantData != nullptr);
    }

    void CloudVolumeBuildPass::BuildInternal()
    {
        AZ::RPI::Scene* scene = m_pipeline->GetScene();
        auto* cloudscapeFeatureProcessor = scene ? scene->GetFeatureProcessor<CloudscapeFeatureProcessor>() : nullptr;
        const AZ::Data::Instance<AZ::RPI::AttachmentImage> volume =
            cloudscapeFeatureProcessor ? cloudscapeFeatureProcessor->GetDensityVolume() : nullptr;
        if (!volume || !cloudscapeFeatureProcessor->GetOccupancyVolume())
        {
            return;
        }

        // В шаблоне прохода слоты без привязки: вложения создаёт и
        // передаёт CloudscapeFeatureProcessor во время работы.
        const auto bindVolume = [&](const char* slotName, const char* shaderInputName,
                                    const AZ::Data::Instance<AZ::RPI::AttachmentImage>& image)
        {
            auto slotBinding = FindAttachmentBinding(AZ::Name(slotName));
            AZ_Error("CloudVolumeBuildPass", !!slotBinding, "Failed to find attachment binding for slot %s", slotName);
            if (!slotBinding || !image)
            {
                return;
            }
            slotBinding->m_shaderInputName = AZ::Name(shaderInputName);
            const AZ::RHI::ImageDescriptor& imageDescriptor = image->GetDescriptor();
            slotBinding->m_unifiedScopeDesc.SetAsImage(AZ::RHI::ImageViewDescriptor::Create3D(
                imageDescriptor.m_format, 0, 0, 0, static_cast<uint16_t>(imageDescriptor.m_size.m_depth - 1)));
            AttachImageToSlot(AZ::Name(slotName), image);
        };
        bindVolume("Output", "m_densityVolume", volume);
        bindVolume("Occupancy", "m_occupancyVolume", cloudscapeFeatureProcessor->GetOccupancyVolume());
    }

    void CloudVolumeBuildPass::CompileResources(const AZ::RHI::FrameGraphCompileContext& context)
    {
        AZ_Assert(m_shaderResourceGroup != nullptr,
            "CloudVolumeBuildPass %s has a null shader resource group when calling Compile.", GetPathName().GetCStr());

        if (m_srgNeedsUpdate && m_shaderConstantData)
        {
            SetCloudDensitySrgConstants(*m_shaderResourceGroup, *m_shaderConstantData);
            m_srgNeedsUpdate = false;
        }

        // Сдвиг ветра и окно меняются каждый кадр.
        AZ::RHI::ShaderInputNameIndex windOffsetIndex("m_windOffsetKm");
        m_shaderResourceGroup->SetConstant(windOffsetIndex, m_frame.m_windOffsetKm);

        const char* cascadeNames[] = { "m_cascadeWindow", "m_cascadeLayout", "m_cascadeRectA", "m_cascadeRectB" };
        for (uint32_t member = 0; member < 4; member++)
        {
            AZ::RHI::ShaderInputNameIndex cascadeIndex(cascadeNames[member]);
            for (uint32_t cascade = 0; cascade < CloudVolumeState::CascadeCount; cascade++)
            {
                const CloudVolumeCascadeFrame& frame = m_frame.m_cascades[cascade];
                const AZ::Vector4& value = member == 0 ? frame.m_window
                    : member == 1 ? frame.m_layout
                    : member == 2 ? frame.m_rectA
                    : frame.m_rectB;
                m_shaderResourceGroup->SetConstant(cascadeIndex, value, cascade);
            }
        }
        AZ::RHI::ShaderInputNameIndex debugModeIndex("m_debugMode");
        m_shaderResourceGroup->SetConstant(debugModeIndex, static_cast<uint32_t>(r_cloudscapeVolumeBuildDebug));
        if (m_shaderConstantData)
        {
            // Непрозрачность колонки в карте дальних облаков считают с тем
            // же ослаблением, что и марш. Ввод компонента - в м^-1.
            const auto& material = m_shaderConstantData->m_cloudMaterialProperties;
            AZ::RHI::ShaderInputNameIndex extinctionIndex("m_extinctionPerKm");
            m_shaderResourceGroup->SetConstant(extinctionIndex,
                (material.m_absorptionCoefficient + material.m_scatteringCoefficient) * 1000.0f);
        }

        // Диспатч покрывает только прямоугольник обновляемых блоков и слои
        // каскадов с работой. Полная сетка - 31 млн потоков - стоит мс даже
        // без работы.
        const uint32_t blockCells = CloudVolumeState::BlockCells;
        const uint32_t x0 = m_frame.m_dispatchX0 / blockCells;
        const uint32_t y0 = m_frame.m_dispatchY0 / blockCells;
        const uint32_t blockWidth = m_frame.m_dispatchWidth == 0 ? 1u
            : (m_frame.m_dispatchX0 + m_frame.m_dispatchWidth + blockCells - 1) / blockCells - x0;
        const uint32_t blockHeight = m_frame.m_dispatchHeight == 0 ? 1u
            : (m_frame.m_dispatchY0 + m_frame.m_dispatchHeight + blockCells - 1) / blockCells - y0;
        uint32_t firstLayer = 0;
        uint32_t blockLayers = 1;
        if (m_frame.m_dispatchWidth != 0)
        {
            // Проход считает каскад по номеру слоя блока: граница каскада
            // кратна блоку.
            uint32_t maxLayer = 0;
            for (uint32_t cascade = 0; cascade < CloudVolumeState::CascadeCount; cascade++)
            {
                const CloudVolumeCascadeFrame& frame = m_frame.m_cascades[cascade];
                if (frame.m_rectA.GetZ() <= 0.0f && frame.m_rectB.GetZ() <= 0.0f)
                {
                    continue;
                }
                const uint32_t layer = static_cast<uint32_t>(frame.m_layout.GetX()) / blockCells;
                firstLayer = AZStd::min(firstLayer, layer);
                maxLayer = AZStd::max(maxLayer, layer + static_cast<uint32_t>(frame.m_layout.GetY()) / blockCells);
            }
            blockLayers = AZStd::max(maxLayer - firstLayer, 1u);
        }
        AZ::RHI::ShaderInputNameIndex blockOriginIndex("m_blockOrigin");
        m_shaderResourceGroup->SetConstant(blockOriginIndex,
            AZ::Vector3(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(firstLayer)));
        SetTargetThreadCounts(blockWidth * blockCells, blockHeight * blockCells, blockLayers * blockCells);

        AZ::RPI::ComputePass::CompileResources(context);
    }

    void CloudVolumeBuildPass::UpdateShaderConstantData(const CloudscapeShaderConstantData& shaderData)
    {
        // Без текстур шума плотность не считают.
        if (!shaderData.m_lowFrequencyNoiseTexture || !shaderData.m_highFrequencyNoiseTexture)
        {
            m_shaderConstantData = nullptr;
            SetEnabled(false);
            return;
        }
        m_shaderConstantData = &shaderData;
        m_srgNeedsUpdate = true;
        if (!IsEnabled())
        {
            SetEnabled(true);
        }
    }

    void CloudVolumeBuildPass::UpdateFrame(const CloudVolumeFrame& frame)
    {
        m_frame = frame;
    }

    void CloudVolumeBuildPass::OnShaderReloadedInternal()
    {
        m_srgNeedsUpdate = true;
        // Новое состояние конвейера компилируется заново.
        m_pipelineReady = false;
    }

    void CloudVolumeBuildPass::BuildCommandListInternal(const AZ::RHI::FrameGraphExecuteContext& context)
    {
        // Состояние конвейера компилируется асинхронно. Пока оно не готово,
        // список команд пропускает диспатч без ошибки, и перестройку
        // объёма нельзя считать выполненной.
        const AZ::RHI::DeviceDispatchItem& deviceItem = m_dispatchItem.GetDeviceDispatchItem(context.GetDeviceIndex());
        m_pipelineReady = deviceItem.m_pipelineState && deviceItem.m_pipelineState->IsInitialized();
        AZ::RPI::ComputePass::BuildCommandListInternal(context);
    }
} // namespace VolumetricClouds
