/*
 * Copyright (c) Galib Arrieta (aka lumbermixalot@github, aka galibzon@github).
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */
#pragma once

#include <AzCore/Memory/SystemAllocator.h>

#include <Atom/RPI.Public/Pass/ComputePass.h>
#include <Atom/RPI.Public/Shader/ShaderResourceGroup.h>

#include <Atom/RHI/FrameGraphExecuteContext.h>

#include <Renderer/CloudVolumeState.h>
#include <Renderer/CloudscapeShaderConstantData.h>

namespace VolumetricClouds
{
    // Вычислительный проход сборки воксельного объёма плотности. Каждый
    // кадр проход пересчитывает клетки окна, перечисленные в CloudVolumeFrame:
    // входящие столбцы или полосу полной перестройки.
    class CloudVolumeBuildPass final
        : public AZ::RPI::ComputePass
    {
        AZ_RPI_PASS(CloudVolumeBuildPass);

    public:
        AZ_RTTI(CloudVolumeBuildPass, "{0D3A1B4C-6D50-4A0F-9B3E-6E1B25B62E7A}", AZ::RPI::ComputePass);
        AZ_CLASS_ALLOCATOR(CloudVolumeBuildPass, AZ::SystemAllocator);

        ~CloudVolumeBuildPass() override = default;

        static AZ::RPI::Ptr<CloudVolumeBuildPass> Create(const AZ::RPI::PassDescriptor& descriptor);

        void UpdateShaderConstantData(const CloudscapeShaderConstantData& shaderData);

        // Задаёт области обновления и сдвиг ветра на кадр.
        void UpdateFrame(const CloudVolumeFrame& frame);

        //! Проход исполнился диспетчером с готовым состоянием конвейера.
        //! Пока конвейер компилируется, список команд пропускает диспатч.
        bool IsPipelineReady() const { return m_pipelineReady; }

    private:
        CloudVolumeBuildPass(const AZ::RPI::PassDescriptor& descriptor);

        void InitializeInternal() override;
        void BuildInternal() override;
        void CompileResources(const AZ::RHI::FrameGraphCompileContext& context) override;
        void BuildCommandListInternal(const AZ::RHI::FrameGraphExecuteContext& context) override;
        void OnShaderReloadedInternal() override;

        bool m_srgNeedsUpdate = true;
        bool m_pipelineReady = false;
        const CloudscapeShaderConstantData* m_shaderConstantData = nullptr;
        CloudVolumeFrame m_frame;
    };
} // namespace VolumetricClouds
