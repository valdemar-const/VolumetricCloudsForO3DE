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

namespace VolumetricClouds
{
    // Provides some of the data used by CloudscapeCS.azsl that describe
    // the value of the parameters for the physical properties
    // of clouds in terms of light propagation and scattering.
    struct CloudMaterialProperties
    {
        AZ_CLASS_ALLOCATOR_DECL;
        AZ_TYPE_INFO_WITH_NAME_DECL(CloudMaterialProperties);
        AZ_RTTI_NO_TYPE_INFO_DECL();

        static void Reflect(AZ::ReflectContext* reflection);

        bool operator==(const CloudMaterialProperties& rhs) const;
        bool operator!=(const CloudMaterialProperties& rhs) const;

        // Капли воды почти не поглощают видимый свет: альбедо рассеяния
        // облака выше 0.99. При альбедо 0.75 многократное рассеяние теряет
        // большую часть энергии, и облако выглядит серым.
        // Ослабление в кучевом облаке: 0.02-0.1 м^-1 при плотности 1.
        // Плотность слоя в геме - доля единицы: у кучевых 0.3, у основания
        // профиля 0.35 от вершины. При 0.04 путь луча в теле равен 80-240 м,
        // и оболочка облака шириной в сотни метров просвечивает: фон за ней
        // виден. 0.32 даёт путь 10-30 м, как в плотном кучевом облаке.
        static constexpr float DEFAULT_ABSORPTION_COEFFICIENT = 0.0001f; //[m-1]
        static constexpr float DEFAULT_SCATTERING_COEFFICIENT = 0.32f; //[m-1]

        // Поглощение по закону Бера, м^-1.
        float m_absorptionCoefficient = DEFAULT_ABSORPTION_COEFFICIENT;

        // Рассеяние по закону Бера, м^-1.
        float m_scatteringCoefficient = DEFAULT_SCATTERING_COEFFICIENT;

        // Excentricity constant in HenyeyGreenstein phase function. Typically 0.2.
        // A number between [-1,1]. The closer it is to 1.0 the more forward scattering.
        // The closer it is to -1.0 the more backward scattering.
        float m_henyeyGreensteinG = 0.2f;

        // Обратный лепесток фазы освещает облако при взгляде от солнца.
        // Малый вес обратного лепестка усиливает серебристый край облака
        // при взгляде на солнце.
        float m_phaseBackLobeG = -0.05f;
        float m_phaseBackLobeWeight = 0.75f;

        // Множитель света облака: прямого солнца, неба и земли. Ослабление
        // не меняет. Калибруют по эталону Ламберта (режим отладки 11):
        // освещённая вершина толстого облака равна белой поверхности с
        // альбедо 0.9 под тем же солнцем и небом.
        float m_radianceScale = 1.0f;

        // These are the a, b, c coefficients that will be used
        // to modulate each multi scaterring octave of light contribution
        // as proposed in the paper "Oz: The Great and Volumetric"
        // http://magnuswrenninge.com/wp-content/uploads/2010/03/Wrenninge-OzTheGreatAndVolumetric.pdf
        // a: Attenuation that affects the optical depth in Beer's Law evaluation.
        // b: Contribution to the scattering coefficient.
        // c: Excentricity Attenuation to the excentricity constant "g" (see @m_henyeyGreensteinG above).
        float m_multiScatteringA = 0.5f;
        float m_multiScatteringB = 0.5f;
        float m_multiScatteringC = 0.5f;

        // Added for scripting reasons.
        float GetAbsorptionCoefficient();
        void  SetAbsorptionCoefficient(float aCoeff);
        float GetScatteringCoefficient();
        void  SetScatteringCoefficient(float sCoeff);
        float GetExcentricity();
        void  SetExcentricity(float excentricity);
        AZ::Vector3 GetMultiScatteringABC();
        void SetMultiScatteringABC(const AZ::Vector3& abc);
    };

} // namespace VolumetricClouds
