/*
 * Copyright (c) Galib Arrieta (aka lumbermixalot@github, aka galibzon@github).
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#pragma once

#include <AzCore/Math/Vector3.h>
#include <AzCore/Math/Vector4.h>
#include <AzCore/std/containers/array.h>

namespace VolumetricClouds
{
    // Направление ветра единичной длины; почти нулевой вектор остаётся
    // нулевым.
    inline AZ::Vector3 NormalizeWindDirection(const AZ::Vector3& direction)
    {
        const float length = direction.GetLength();
        return AZ::IsClose(length, 0.0f, 0.01f) ? AZ::Vector3::CreateZero() : direction / length;
    }

    // Константы одного каскада объёма на кадр. Формат совпадает с SRG
    // проходов CloudVolumeBuildPass и CloudscapeComputePass.
    struct CloudVolumeCascadeFrame
    {
        // x, y - номер клетки левого нижнего угла окна в системе воздуха,
        // z - воксель, км.
        AZ::Vector4 m_window = AZ::Vector4::CreateZero();
        // x - смещение слоёв каскада в общей текстуре, y - число слоёв,
        // z - нижняя граница по высоте, км, w - воксель по высоте, км.
        AZ::Vector4 m_layout = AZ::Vector4::CreateZero();
        // Обновляемые клетки окна: x0, y0, ширина, высота. Ширина или
        // высота 0 означает, что прямоугольник пуст.
        AZ::Vector4 m_rectA = AZ::Vector4::CreateZero();
        AZ::Vector4 m_rectB = AZ::Vector4::CreateZero();
    };

    // Данные кадра для проходов воксельного объёма.
    struct CloudVolumeFrame
    {
        AZ::Vector3 m_windOffsetKm = AZ::Vector3::CreateZero();
        AZStd::array<CloudVolumeCascadeFrame, 4> m_cascades;
        // Прямоугольник диспатча в клетках окна. Ширина 0 - работы нет.
        uint32_t m_dispatchX0 = 0;
        uint32_t m_dispatchY0 = 0;
        uint32_t m_dispatchWidth = 0;
        uint32_t m_dispatchHeight = 0;
    };

    // Окна каскадов воксельного объёма. Решётка каждого каскада
    // неподвижна в системе воздуха, а окно следует за камерой. Окно идёт
    // по замкнутой текстуре: клетка с номером по модулю GridSize, поэтому
    // столбец, ушедший назад, перезаписывают входящим спереди и объём
    // не копируют.
    class CloudVolumeState
    {
    public:
        static constexpr uint32_t CascadeCount = 4;
        static constexpr uint32_t GridSize = 512;
        static constexpr uint32_t TotalSlices = 120;
        // Сторона блока в клетках. Группа потоков сборки считает один блок
        // и пишет его максимум в сетку занятости; окно кратно блоку.
        static constexpr uint32_t BlockCells = 8;
        static constexpr uint32_t CoarseGridSize = GridSize / BlockCells;
        static constexpr uint32_t CoarseSliceCount = 15;
        // Нижняя граница полосы первого каскада, км. Полоса каскада i
        // кончается на FirstBandKm * 2^(i+1) - это половина ширины окна.
        static constexpr float FirstBandKm = 10.0f;
        static constexpr float HeightMarginKm = 0.05f;
        static constexpr AZStd::array<uint32_t, CascadeCount> MaxSlices{ 64, 32, 16, 8 };

        // Слой облаков задаёт диапазон высот объёма. Диапазон изменился -
        // следующие кадры полностью перестраивают объём в пределах
        // бюджета на кадр.
        void SetSlab(float slabBaseKm, float slabThicknessKm);

        // Ветер задаёт скорость дрейфа решётки. Содержимое вокселей от
        // ветра не зависит, перестройка не нужна.
        void SetWindVector(const AZ::Vector3& windVectorKmPerSec);

        // Параметры плотности изменились: объём перестраивают целиком.
        void RequestFullRebuild();

        // Считает области обновления кадра и сдвиг ветра. Позиция камеры -
        // в мировых координатах (ENU), км.
        void Update(const AZ::Vector3& cameraPositionKm, float deltaTimeSec, uint32_t maxVoxelsPerFrame,
            CloudVolumeFrame& outFrame);

        static float VoxelKm(uint32_t cascade)
        {
            return 4.0f * FirstBandKm * static_cast<float>(1u << cascade) / static_cast<float>(GridSize);
        }

    private:
        // Вошедшая полоса окна: вошедшие клетки по короткой оси (диапазон
        // в абсолютных клетках [m_min, m_max)) и число рядов блоков по
        // длинной оси, которые уже пересчитали.
        struct PendingStrip
        {
            bool m_active = false;
            int32_t m_min = 0;
            int32_t m_max = 0;
            uint32_t m_progress = 0;
        };

        struct Cascade
        {
            int32_t m_windowMinX = 0;
            int32_t m_windowMinY = 0;
            // Первая строка окна, которую ещё не перестроили.
            int32_t m_rebuildRow = 0;
            // m_fromX - полоса, вошедшая по оси X (тянется по Y).
            PendingStrip m_fromX;
            PendingStrip m_fromY;
        };

        // Записывает в прямоугольник следующую порцию полосы: ряды блоков
        // по длинной оси от m_progress. Возвращает число блоков полосы.
        uint32_t TakePendingStrip(PendingStrip& strip, int32_t windowMin, AZ::Vector4& outRect,
            bool alongX, uint32_t maxBlockRows);

        AZStd::array<Cascade, CascadeCount> m_cascades;
        AZ::Vector3 m_windOffsetKm = AZ::Vector3::CreateZero();
        AZ::Vector3 m_windVectorKmPerSec = AZ::Vector3::CreateZero();
        float m_heightBaseKm = 0.0f;
        float m_heightKm = 1.0f;
        bool m_configured = false;
    };
} // namespace VolumetricClouds
