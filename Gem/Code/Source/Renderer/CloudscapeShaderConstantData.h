/*
* Copyright (c) Galib Arrieta (aka lumbermixalot@github, aka galibzon@github).
*
* SPDX-License-Identifier: Apache-2.0 OR MIT
*
*/
#pragma once

#include <AzCore/RTTI/TypeInfoSimple.h>
#include <AzCore/Memory/SystemAllocator.h>
#include <AzCore/Math/Vector3.h>
#include <AzCore/Math/Color.h>

#include <Atom/RPI.Reflect/Image/Image.h>
#include <Atom/RPI.Public/Shader/ShaderResourceGroup.h>

#include <SkyAtmosphere/SkyAtmosphereFeatureProcessorInterface.h>

#include <Renderer/CloudMaterialProperties.h>
#include <Renderer/CloudLayers.h>

namespace VolumetricClouds
{
    // Consolidates all the data for the shader constants needed
    // by the cloudscape shader.
    // See declaration of CloudscapeComponentConfig for details on each parameter.
    struct CloudscapeShaderConstantData
    {
        AZ_CLASS_ALLOCATOR_DECL;
        AZ_TYPE_INFO_WITH_NAME_DECL(CloudscapeShaderConstantData);
        AZ_RTTI_NO_TYPE_INFO_DECL();

        virtual ~CloudscapeShaderConstantData() = default;

        static void Reflect(AZ::ReflectContext* reflection);

        // Only compares the reflected parameters.
        bool operator==(const CloudscapeShaderConstantData& rhs) const;
        bool operator!=(const CloudscapeShaderConstantData& rhs) const;

        // Used to scale world position XYZ when sampling
        // the Noise Textures during ray marching.
        float m_uvwScale = 0.25;
        // Maximum number of mip levels to consider when sampling
        // the low frequency texture. It will be clamped at runtime to the number
        // of mips available in the low frequency texture.
        // Also the clamping will make sure this value is never less than 1.
        uint32_t m_maxMipLevels = 10;
        // Clamped version of @m_maxMipLevels. Calculated at runtime.
        // A value between 1 and mip counts in low freq noise texture.
        uint32_t m_clampedMipLevels = 10; // DO NOT REFLECT

        // Ray Marching Steps, for performance/quality tradeoff.
        // These are the steps uses to ray march the clouds slab and calculate
        // the transmittance for each pixel.
        uint8_t m_minRayMarchingSteps = 32;
        uint8_t m_maxRayMarchingSteps = 64;

        // Радиус планеты, км. С указанной сущностью атмосферы его каждый
        // кадр берут из компонента неба, иначе остаётся значение по умолчанию.
        float m_planetRadiusKm = 6371.0f;
        // Distance, above sea level, where the cloud slab begins.
        float m_cloudSlabDistanceAboveSeaLevelKm = 1.5f;
        // Clouds will be present only within the thickness
        // of the cloud slab.
        float m_cloudSlabThicknessKm = 3.5f;

        AZ::Vector3 m_sunColor = { 1.0f, 1.0f, 1.0f }; // DO NOT REFLECT (comes from an entity)
        // Без сущности атмосферы: освещённость солнца для облаков в единицах
        // сцены. С ней: множитель к освещённости направленного света.
        float m_sunLightIntensity = 1.0f;
        // Освещённость солнца для шейдера в единицах сцены. Заполняет
        // контроллер: произведение освещённости света и множителя.
        float m_sunLightIlluminance = 1.0f; // DO NOT REFLECT (runtime only)
        // Признак: геометрию атмосферы и параметры света читают у связанных
        // сущностей.
        bool m_linkedToAtmosphere = false; // DO NOT REFLECT (runtime only)
        AZ::Color m_ambientLightColor = { 0.55f, 0.7f, 1.0f, 1.0f };
        float m_ambientLightIntensity = 1.0f;
        // The shader expects a normalized vector.
        AZ::Vector3 m_directionTowardsTheSun = {0.0f, 0.0f, 1.0f}; // DO NOT REFLECT (comes from an entity)

        CloudMaterialProperties m_cloudMaterialProperties;

        //////////////////////////////////////////////////////////////
        // ******************* Weather Data Start
        // The weather map is a texture representing a squared area.
        // The length of each side of the square is measured in kilometers.
        float m_weatherMapSizeKm = 60.0;
        float m_globalCloudCoverage = 0.75; // Не используют: покрытие задают слои.
        float m_globalCloudDensity = 1.0; // Не используют: плотность задают слои.
        float m_windSpeedKmPerSec = 0.015f;
        AZ::Vector3 m_windDirection = { 1.0f, 1.0f, 0.0f };
        // Floating origin: накопленный сдвиг системы координат уровня
        // относительно мировых (ENU) координат, км. Шум облаков берут от
        // мировых координат: координаты уровня минус этот сдвиг.
        AZ::Vector3 m_worldOriginOffsetKm = AZ::Vector3::CreateZero(); // DO NOT REFLECT (runtime only)
        // Pushes the top of the clouds along the wind direction by this
        // distance. Useful for dramatic/artistic effects.
        float m_cloudTopOffsetKm = 0.0;
        // Сужает переход плотности на краю облака: при 1 край полупрозрачный
        // шириной в сотни метров, при 4 край кучевого облака чёткий.
        float m_cloudEdgeSharpness = 4.0;
        // Степень профиля плотности у края: 1 - линейный переход, 0.5 -
        // край почти сразу даёт полную плотность.
        float m_cloudEdgeDensityPower = 0.5;
        // Пасмурный режим: балл в октах, с которого просветы затягивает
        // дымкой, и степень кривой нарастания. 1 - линейная рампа, выше 1 -
        // в начале медленно, в конце быстро, ниже 1 - наоборот.
        float m_overcastStartOktas = 7.5;
        float m_overcastCurve = 1.0;

        // Контраст пятен пасмурности: во сколько раз усиливают модуляцию
        // толщины и плотности пелены при высоком балле. 1 - без усиления.
        float m_overcastPatchContrast = 1.5f;
        // Волнистость верхней поверхности пелены при высоком балле:
        // 0 - ровный верх, 1 - полный разброс высоты вершин.
        float m_overcastRelief = 0.5f;
        // Серебряная кайма: усиление узкой доли фазы к солнцу и её ширина.
        // 0 - выключена. Spread вычитают из 0.99: меньше - уже кайма.
        float m_silverLiningIntensity = 2.0f;
        float m_silverLiningSpread = 0.1f;

        // Яркость неба в кадре: LUT неба гема SkyAtmosphere домножают на
        // масштаб единиц сцены при выводе (SkyAtmosphere::SkySceneExposure).
        // Свет неба для облаков берут в тех же единицах: без множителя тени
        // облаков в двадцать раз темнее видимого неба.

        // Геометрия атмосферы по умолчанию, км: радиус планеты и толщина.
        // Их применяют, пока сущность атмосферы не указана: обе таблицы неба
        // параметризованы ими, и другая толщина даёт неверный адрес выборки.
        static constexpr float DefaultAtmospherePlanetRadiusKm = 6360.0f;
        static constexpr float DefaultAtmosphereHeightKm = 100.0f;

        // Свет неба из гема SkyAtmosphere: x, y - радиусы внутренней и
        // внешней сфер атмосферы (км), w - масштаб единиц сцены. Ось z
        // заполняет проход по результату поиска LUT.
        AZ::Vector4 m_skyLightParams = AZ::Vector4(DefaultAtmospherePlanetRadiusKm,
            DefaultAtmospherePlanetRadiusKm + DefaultAtmosphereHeightKm, 0.0f,
            SkyAtmosphere::SkySceneExposure); // DO NOT REFLECT

        // Свет солнца из направленного света: x - угловой радиус диска с
        // запасом на рефракцию, рад. Он задаёт ширину полутени тени планеты
        // в облаках. y - масштаб сумеречного пола: без атмосферы равен 1,
        // с атмосферой пол следует за яркостью неба.
        static constexpr float DefaultSunAngularRadiusRad = 0.0052f;
        AZ::Vector4 m_sunLightParams = AZ::Vector4(DefaultSunAngularRadiusRad, 1.0f, 0.0f, 0.0f); // DO NOT REFLECT

        // Освещённость солнца для шейдера, единицы сцены.
        float GetSunLightIlluminance() const
        {
            return m_linkedToAtmosphere ? m_sunLightIlluminance : m_sunLightIntensity;
        }

        // Радиус планеты редактируют, только пока атмосфера не связана:
        // иначе каждый кадр перезаписывает значение из компонента неба.
        bool IsPlanetRadiusReadOnly() const
        {
            return m_linkedToAtmosphere;
        }

        // Слои облаков по родам. У каждого слоя своё покрытие и свои высоты.
        // Слой облаков (m_cloudSlab*) охватывает все слои с ненулевым баллом.
        StratusLayer m_stratus;
        StratocumulusLayer m_stratocumulus;
        CumulusLayer m_cumulus;
        AltocumulusLayer m_altocumulus;

        // Значения слоев для шейдера. Слоистые облака держатся ниже
        // слоисто-кучевых: при пересечении слоистые опускаются.
        void GetLayerParams(CloudLayerParams& stratus, CloudLayerParams& stratocumulus, CloudLayerParams& cumulus,
            CloudLayerParams& altocumulus) const;
        // Нижняя граница и толщина слоя облаков, км. Без активных слоев
        // возвращает m_cloudSlabDistanceAboveSeaLevelKm и m_cloudSlabThicknessKm.
        void GetEffectiveSlab(float& baseKm, float& thicknessKm) const;
        // Необязательная RGBA-карта погоды. R: покрытие (0 - ясно, 0.5 - балл
        // слоя, 1 - вдвое больше), B: доля толщины слоя, A: плотность
        // (0.5 - плотность слоя).
        AZ::Data::Instance<AZ::RPI::Image> m_weatherMap; // DO NOT REFLECT
        // ******************* Weather Data End
        //////////////////////////////////////////////////////////////


        // May come from a realtime texture generator (AttachmentImage)
        // or from a file (StreamingImage)
        AZ::Data::Instance<AZ::RPI::Image> m_lowFrequencyNoiseTexture; // DO NOT REFLECT (comes from an entity)

        // May come from a realtime texture generator (AttachmentImage)
        // or from a file (StreamingImage)

        AZ::Data::Instance<AZ::RPI::Image> m_highFrequencyNoiseTexture; // DO NOT REFLECT (comes from an entity)
    };

    // Записывает в SRG константы и текстуры плотности облаков - те, что
    // читает SampleCloudDensity из CloudscapeDensity.azsli. Функцию
    // вызывают проходы марша и сборки объёма, поэтому оба считают
    // плотность одними данными.
    void SetCloudDensitySrgConstants(AZ::RPI::ShaderResourceGroup& srg, const CloudscapeShaderConstantData& data);

} // namespace VolumetricClouds
