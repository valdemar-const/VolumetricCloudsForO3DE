/*
 * Copyright (c) Galib Arrieta (aka lumbermixalot@github, aka galibzon@github).
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#include <AzCore/std/algorithm.h>

#include "CloudVolumeState.h"

namespace VolumetricClouds
{
    namespace
    {
        int32_t FloorToInt(float value)
        {
            return static_cast<int32_t>(floorf(value));
        }

        // Блоки диапазона клеток [lo, hi) в координатах окна.
        void BlockSpan(int32_t lo, int32_t hi, int32_t windowMin, int32_t& firstBlock, int32_t& lastBlock)
        {
            const float blockCells = static_cast<float>(CloudVolumeState::BlockCells);
            firstBlock = FloorToInt(static_cast<float>(lo - windowMin) / blockCells);
            lastBlock = -FloorToInt(-static_cast<float>(hi - windowMin) / blockCells);
        }

        bool IsEmptyRect(const AZ::Vector4& rect)
        {
            return rect.GetZ() <= 0.0f || rect.GetW() <= 0.0f;
        }

        void ExpandBounds(const AZ::Vector4& rect, int32_t& minX, int32_t& minY, int32_t& maxX, int32_t& maxY)
        {
            if (IsEmptyRect(rect))
            {
                return;
            }
            const int32_t x0 = static_cast<int32_t>(rect.GetX());
            const int32_t y0 = static_cast<int32_t>(rect.GetY());
            const int32_t x1 = x0 + static_cast<int32_t>(rect.GetZ());
            const int32_t y1 = y0 + static_cast<int32_t>(rect.GetW());
            minX = AZStd::min(minX, x0);
            minY = AZStd::min(minY, y0);
            maxX = AZStd::max(maxX, x1);
            maxY = AZStd::max(maxY, y1);
        }
    }

    void CloudVolumeState::RequestFullRebuild()
    {
        m_configured = true;
        for (Cascade& cascade : m_cascades)
        {
            cascade.m_rebuildRow = 0;
            cascade.m_fromX.m_active = false;
            cascade.m_fromY.m_active = false;
        }
    }

    void CloudVolumeState::SetSlab(float slabBaseKm, float slabThicknessKm)
    {
        const float heightBaseKm = slabBaseKm - HeightMarginKm;
        const float heightKm = AZStd::max(slabThicknessKm + 2.0f * HeightMarginKm, 0.1f);
        if (m_configured && AZ::IsClose(heightBaseKm, m_heightBaseKm, 1e-4f) && AZ::IsClose(heightKm, m_heightKm, 1e-4f))
        {
            return;
        }
        m_heightBaseKm = heightBaseKm;
        m_heightKm = heightKm;
        RequestFullRebuild();
    }

    void CloudVolumeState::SetWindVector(const AZ::Vector3& windVectorKmPerSec)
    {
        m_windVectorKmPerSec = windVectorKmPerSec;
    }

    uint32_t CloudVolumeState::TakePendingStrip(PendingStrip& strip, int32_t windowMin, AZ::Vector4& outRect,
        bool alongX, uint32_t maxBlockRows)
    {
        outRect = AZ::Vector4::CreateZero();
        if (!strip.m_active)
        {
            return 0;
        }
        // Клетки, ушедшие за окно, больше не нужны.
        const int32_t lo = AZStd::max(strip.m_min, windowMin);
        const int32_t hi = AZStd::min(strip.m_max, windowMin + static_cast<int32_t>(GridSize));
        const int32_t blockRows = static_cast<int32_t>(CoarseGridSize);
        const uint32_t progress = AZStd::min(strip.m_progress, static_cast<uint32_t>(blockRows));
        if (lo >= hi || progress >= static_cast<uint32_t>(blockRows))
        {
            strip.m_active = false;
            strip.m_progress = 0;
            return 0;
        }

        int32_t firstBlock = 0;
        int32_t lastBlock = 0;
        BlockSpan(lo, hi, windowMin, firstBlock, lastBlock);
        const int32_t blockCells = static_cast<int32_t>(BlockCells);
        const uint32_t rows = AZStd::min(maxBlockRows, static_cast<uint32_t>(blockRows) - progress);

        // Полосу идут от дальнего края окна: клетки у края почти не
        // влияют на кадр, их пересчитывают последними.
        const uint32_t startRow = blockRows - progress - rows;
        outRect = alongX
            ? AZ::Vector4(static_cast<float>(firstBlock * blockCells), static_cast<float>(startRow * blockCells),
                static_cast<float>((lastBlock - firstBlock) * blockCells), static_cast<float>(rows * blockCells))
            : AZ::Vector4(static_cast<float>(startRow * blockCells), static_cast<float>(firstBlock * blockCells),
                static_cast<float>(rows * blockCells), static_cast<float>((lastBlock - firstBlock) * blockCells));

        strip.m_progress += rows;
        if (strip.m_progress >= static_cast<uint32_t>(blockRows))
        {
            strip.m_active = false;
            strip.m_progress = 0;
        }
        return rows * static_cast<uint32_t>(lastBlock - firstBlock);
    }

    void CloudVolumeState::Update(const AZ::Vector3& cameraPositionKm, float deltaTimeSec, uint32_t maxVoxelsPerFrame,
        CloudVolumeFrame& outFrame)
    {
        m_windOffsetKm += m_windVectorKmPerSec * deltaTimeSec;
        outFrame.m_windOffsetKm = m_windOffsetKm;

        uint32_t voxelsLeft = maxVoxelsPerFrame;
        uint32_t sliceOffset = 0;
        int32_t minX = static_cast<int32_t>(GridSize);
        int32_t minY = static_cast<int32_t>(GridSize);
        int32_t maxX = -1;
        int32_t maxY = -1;

        // Вошедшую полосу считают рядами блоков: граница блока при 200 м/с
        // пересекается раз в 2-6 секунд, и вся полоса за один кадр стоила
        // бы до 6 мс.
        constexpr uint32_t MaxPendingBlockRowsPerFrame = 3;

        // Вошедшие клетки копят одной полосой. Пока полосу не пересчитали,
        // новые клетки расширяют её по короткой оси, и проход по длинной
        // оси начинается заново.
        const auto addPending = [](PendingStrip& strip, int32_t lo, int32_t hi)
        {
            if (strip.m_active)
            {
                lo = AZStd::min(strip.m_min, lo);
                hi = AZStd::max(strip.m_max, hi);
            }
            strip.m_active = true;
            strip.m_min = lo;
            strip.m_max = hi;
            strip.m_progress = 0;
        };

        for (uint32_t index = 0; index < CascadeCount; index++)
        {
            const float voxelKm = VoxelKm(index);
            const uint32_t slices = MaxSlices[index];
            Cascade& cascade = m_cascades[index];

            // Клетка камеры в системе воздуха задаёт центр окна. Окно
            // кратно блоку: все потоки группы лежат в одном блоке.
            const AZ::Vector3 airCameraKm = cameraPositionKm - m_windOffsetKm;
            const int32_t halfGrid = static_cast<int32_t>(GridSize / 2);
            const int32_t blockCells = static_cast<int32_t>(BlockCells);
            const int32_t windowMinX = blockCells * FloorToInt(airCameraKm.GetX() / voxelKm / blockCells) - halfGrid;
            const int32_t windowMinY = blockCells * FloorToInt(airCameraKm.GetY() / voxelKm / blockCells) - halfGrid;
            const int32_t shiftX = windowMinX - cascade.m_windowMinX;
            const int32_t shiftY = windowMinY - cascade.m_windowMinY;
            // Скачок камеры больше половины окна: старые клетки лежат вне
            // окна, и объём перестраивают целиком.
            if (!m_configured || AZStd::abs(shiftX) > halfGrid || AZStd::abs(shiftY) > halfGrid)
            {
                RequestFullRebuild();
            }
            cascade.m_windowMinX = windowMinX;
            cascade.m_windowMinY = windowMinY;

            const int32_t gridSize = static_cast<int32_t>(GridSize);
            AZ::Vector4 rectA = AZ::Vector4::CreateZero();
            AZ::Vector4 rectB = AZ::Vector4::CreateZero();
            if (cascade.m_rebuildRow < gridSize)
            {
                // Полная перестройка полосами сверху вниз. Полоса кратна
                // блоку. Бюджет делят каскады по порядку: первый каскад
                // самый дорогой. Каскад, которому бюджета кадра не
                // хватило, ждёт следующего кадра.
                const uint32_t voxelsPerRow = GridSize * slices * CellCost[index];
                const uint32_t budgetRows = (voxelsLeft / voxelsPerRow / BlockCells) * BlockCells;
                const uint32_t rows = voxelsLeft == 0 ? 0u : AZStd::max(BlockCells, AZStd::min(
                    static_cast<uint32_t>(gridSize - cascade.m_rebuildRow), budgetRows));
                if (rows > 0)
                {
                    rectA = AZ::Vector4(0.0f, static_cast<float>(cascade.m_rebuildRow),
                        static_cast<float>(GridSize), static_cast<float>(rows));
                }
                cascade.m_rebuildRow += static_cast<int32_t>(rows);
                voxelsLeft = rows >= budgetRows ? 0u : voxelsLeft - rows * voxelsPerRow;
                cascade.m_fromX.m_active = false;
                cascade.m_fromY.m_active = false;
            }
            else
            {
                // Вошедшие клетки: клетка, вошедшая спереди, занимает
                // тексель клетки, ушедшей назад.
                if (shiftX != 0)
                {
                    // Полоса вошла по X и тянется по Y: берут все ряды Y.
                    const int32_t lo = shiftX > 0 ? windowMinX + gridSize - shiftX : windowMinX;
                    addPending(cascade.m_fromX, lo, lo + AZStd::abs(shiftX));
                }
                if (shiftY != 0)
                {
                    const int32_t lo = shiftY > 0 ? windowMinY + gridSize - shiftY : windowMinY;
                    addPending(cascade.m_fromY, lo, lo + AZStd::abs(shiftY));
                }
                TakePendingStrip(cascade.m_fromX, windowMinX, rectA, true, MaxPendingBlockRowsPerFrame);
                TakePendingStrip(cascade.m_fromY, windowMinY, rectB, false, MaxPendingBlockRowsPerFrame);
            }

            CloudVolumeCascadeFrame& frame = outFrame.m_cascades[index];
            frame.m_window = AZ::Vector4(static_cast<float>(windowMinX), static_cast<float>(windowMinY), voxelKm, 0.0f);
            frame.m_layout = AZ::Vector4(static_cast<float>(sliceOffset), static_cast<float>(slices),
                m_heightBaseKm, m_heightKm / static_cast<float>(slices));
            frame.m_rectA = rectA;
            frame.m_rectB = rectB;
            ExpandBounds(rectA, minX, minY, maxX, maxY);
            ExpandBounds(rectB, minX, minY, maxX, maxY);
            sliceOffset += slices;
        }

        outFrame.m_dispatchX0 = maxX < 0 ? 0u : static_cast<uint32_t>(minX);
        outFrame.m_dispatchY0 = maxY < 0 ? 0u : static_cast<uint32_t>(minY);
        outFrame.m_dispatchWidth = maxX < 0 ? 0u : static_cast<uint32_t>(maxX - minX);
        outFrame.m_dispatchHeight = maxY < 0 ? 0u : static_cast<uint32_t>(maxY - minY);
    }
} // namespace VolumetricClouds
