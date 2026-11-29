/*
* Copyright (c) Galib Arrieta (aka lumbermixalot@github, aka galibzon@github).
*
* SPDX-License-Identifier: Apache-2.0 OR MIT
*
*/

#pragma once

#include <Atom/RPI.Reflect/Image/StreamingImageAsset.h>

#include <Atom/RPI.Public/Buffer/Buffer.h>
#include <Atom/RPI.Public/PipelineState.h>
#include <Atom/RPI.Public/Shader/ShaderResourceGroup.h>
#include <Atom/RPI.Public/ViewportContextBus.h>
#include <Atom/RPI.Public/FeatureProcessor.h>
#include <Atom/RPI.Public/Pass/ComputePass.h>

#include <AzCore/std/chrono/chrono.h>

#include <Renderer/CloudTexturePresentationData.h>
#include <Renderer/CloudVolumeState.h>
#include <Renderer/Passes/CloudTextureComputeData.h>
#include <Renderer/CloudscapeShaderConstantData.h>

class AZ::RPI::Scene;

namespace VolumetricClouds
{
    class CloudscapeFeatureProcessor final
        : public AZ::RPI::FeatureProcessor
    {
    public:
        AZ_CLASS_ALLOCATOR(CloudscapeFeatureProcessor, AZ::SystemAllocator)
            AZ_RTTI(CloudscapeFeatureProcessor, "{B644679D-5585-4335-92C3-DFE0DD6AA186}", AZ::RPI::FeatureProcessor);

        static void Reflect(AZ::ReflectContext* context);

        CloudscapeFeatureProcessor() = default;
        virtual ~CloudscapeFeatureProcessor() = default;

        void UpdateShaderConstantData(const CloudscapeShaderConstantData& shaderData);

    private:
        CloudscapeFeatureProcessor(const CloudscapeFeatureProcessor&) = delete;

        friend class CloudscapeComputePass;
        friend class CloudscapeRasterPass;
        friend class CloudVolumeBuildPass;
        //friend class DepthBufferCopyPass;

        static constexpr char LogName[] = "CloudscapeFeatureProcessor";

        void ActivateInternal();

        //! Создаёт общую 3D-текстуру плотности четырёх каскадов.
        void CreateDensityVolume();

        //! Находит окна каскадов на кадр и передаёт их проходам сборки и
        //! марша. Окна следуют за камерой, сдвиг ветра копится по времени.
        void UpdateCloudVolume();

        //! Пересоздаёт выходные текстуры при изменении размера вьюпорта
        //! и ставит проходы облаков в очередь на перестройку.
        void ResizeOutputAttachmentsIfNeeded();
        void CreateOutputAttachments();

        // Параметры плотности, по которым собран объём. Изменение любого
        // поля запускает полную перестройку.
        static bool IsDensityDataEqual(const CloudscapeShaderConstantData& a, const CloudscapeShaderConstantData& b);
        CloudscapeShaderConstantData m_volumeDensityData;
        bool m_hasVolumeDensityData = false;

        AZ::Data::Instance<AZ::RPI::AttachmentImage> CreateCloudscapeOutputAttachment(const AZ::Name& attachmentName
            , const AzFramework::WindowSize attachmentSize, AZ::RHI::Format format) const;

        // Call by the passes owned by this feature processor.
        AZ::Data::Instance<AZ::RPI::AttachmentImage> GetOutput0ImageAttachment() { return m_cloudOutput0; }
        AZ::Data::Instance<AZ::RPI::AttachmentImage> GetOutput1ImageAttachment() { return m_cloudOutput1; }
        AZ::Data::Instance<AZ::RPI::AttachmentImage> GetTraceImageAttachment() { return m_cloudTrace; }
        AZ::Data::Instance<AZ::RPI::AttachmentImage> GetSkyVolumeLUT() { return m_skyVolumeLUT; }
        AZ::Data::Instance<AZ::RPI::AttachmentImage> GetSkyVolumeFallback() { return m_skyVolumeFallback; }
        AZ::Data::Instance<AZ::RPI::AttachmentImage> GetDensityVolume() { return m_densityVolume; }
        AZ::Data::Instance<AZ::RPI::AttachmentImage> GetOccupancyVolume() { return m_occupancyVolume; }

        //! Находит объём дымки гема SkyAtmosphere и перестраивает растровый
        //! проход, если объём появился, исчез или сменился.
        void UpdateSkyVolumeLUT();

        //! Находит LUT неба и трансмиссии гема SkyAtmosphere и передаёт их
        //! вычислительному проходу: ambient облаков берут из яркости неба,
        //! солнце ослабляют трансмиссией атмосферы. Без гема проход
        //! получает заглушки.
        void UpdateSkyLightLUTs();

        //! Пишет в журнал время GPU проходов, если включена r_cloudscapeGpuTiming.
        void LogGpuTiming();

        //! Считает время кадра между вызовами Simulate. С r_cloudscapeVolumeDebug
        //! пишет максимум и число кадров длиннее 17.5, 25 и 50 мс раз в 120 кадров.
        void TrackFrameTime();

        //////////////////////////////////////////////////////////////////
        //! AZ::RPI::FeatureProcessor overrides START...
        void Activate() override;
        void Deactivate() override;
        void Simulate(const SimulatePacket&) override;
        void AddRenderPasses(AZ::RPI::RenderPipeline* renderPipeline) override;
        //! AZ::RPI::FeatureProcessor overrides END ...
        ///////////////////////////////////////////////////////////////////

        static constexpr const char* FeatureProcessorName = "CloudscapeFeatureProcessor";

        // There are two fullscreen sized "render attachments" for the cloudscape.
        // They are owned by this feature processor.
        // Each frame one of the attachments is the current attachment and the other
        // represents the previous frame. This means that for all the passes involved
        // in cloudscape rendering these attachments become "Imported" attachments.
        AZ::Data::Instance<AZ::RPI::AttachmentImage> m_cloudOutput0;
        AZ::Data::Instance<AZ::RPI::AttachmentImage> m_cloudOutput1;
        // Сэмплы марша: один на блок 2x2 пикселей.
        AZ::Data::Instance<AZ::RPI::AttachmentImage> m_cloudTrace;

        // Воксельный объём плотности: четыре каскада в одной текстуре
        // 512 x 512 x 136, R16F.
        AZ::Data::Instance<AZ::RPI::AttachmentImage> m_densityVolume;
        // Максимум плотности блока 8x8x8 вокселей, сетка 64 x 64 x 15.
        AZ::Data::Instance<AZ::RPI::AttachmentImage> m_occupancyVolume;
        CloudVolumeState m_volumeState;
        CloudVolumeFrame m_volumeFrame;
        AZStd::chrono::steady_clock::time_point m_lastVolumeUpdateTime = AZStd::chrono::steady_clock::now();

        // Объём 32^3 гема SkyAtmosphere: дымка и пропускание по глубине кадра.
        AZ::Data::Instance<AZ::RPI::AttachmentImage> m_skyVolumeLUT;
        AZ::Data::Instance<AZ::RPI::AttachmentImage> m_skyVolumeFallback;

        // LUT неба и трансмиссии гема SkyAtmosphere для света облаков.
        // Заглушки: чёрное небо и белая трансмиссия.
        AZ::Data::Instance<AZ::RPI::AttachmentImage> m_skyViewLUT;
        AZ::Data::Instance<AZ::RPI::AttachmentImage> m_skyTransmittanceLUT;
        AZ::Data::Instance<AZ::RPI::AttachmentImage> m_skyViewLUTFallback;
        AZ::Data::Instance<AZ::RPI::AttachmentImage> m_skyTransmittanceLUTFallback;

        // We need a copy of the previous frame depth buffer, because we reproject 15/16 pixels each frame.
        // This causes visible artifacts at the borders of moving objects. The solution is that if
        // in the current frame a pixel is one of those non-raymarched pixels, and it is visible now, but was not visible
        // in the previous frame then we can choose to ray march it, or interpolate it.
        AZ::Data::Instance<AZ::RPI::AttachmentImage> m_previousFrameDepthBuffer; 

        // We keep track of the number of rendered frames so we can do the modulo 16 and pass
        // the counter to the Cloudscape passes so they know who is the current frame and who is the
        // previous frame.
        uint32_t m_frameCounter = 0;

        // The passes managed by this feature processor.
        CloudVolumeBuildPass* m_cloudVolumeBuildPass = nullptr;
        CloudscapeComputePass* m_cloudscapeComputePass = nullptr;
        AZ::RPI::ComputePass* m_cloudscapeReprojectionPass = nullptr;
        CloudscapeRasterPass* m_cloudscapeRenderPass = nullptr;

        // Shader constants for m_cloudscapeReprojectionPass
        AZ::RHI::ShaderInputNameIndex m_pixelIndex4x4Index = "m_pixelIndex4x4";
        // Сдвиг координат уровня за прошлый кадр, метры: репроекция
        // компенсирует перебазирование геоякоря.
        AZ::RHI::ShaderInputNameIndex m_originShiftDeltaMIndex = "m_originShiftDeltaM";

        const CloudscapeShaderConstantData* m_shaderConstantData = nullptr;

        // Мировой сдвиг уровня из прошлого кадра репроекции, км.
        AZ::Vector3 m_prevWorldOriginOffsetKm = AZ::Vector3::CreateZero();

        // Максимумы времени GPU между печатями замера, мс.
        double m_maxVolumeMs = 0.0;
        double m_maxMarchMs = 0.0;

        // Время кадра между вызовами Simulate: максимум и число кадров
        // длиннее 17.5, 25 и 50 мс. Счётчики сбрасывают при печати замера.
        AZStd::chrono::steady_clock::time_point m_lastFrameTime = AZStd::chrono::steady_clock::now();
        float m_maxFrameMs = 0.0f;
        uint32_t m_framesOver17Ms = 0;
        uint32_t m_framesOver25Ms = 0;
        uint32_t m_framesOver50Ms = 0;
        // Стенд полёта применил стартовое положение камеры.
        bool m_flyTestStarted = false;

        ////////////////////////////////////////////////////

        AzFramework::WindowSize m_viewportSize{0,0};

        // Входит в имя текстур: новое вложение не совпадает по имени
        // со старым, которое конвейер ещё держит до конца кадра.
        uint32_t m_attachmentGeneration = 0;
    };
} // namespace VolumetricClouds
