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

    void CloudVolumeState::DeactivatePending(Cascade& cascade)
    {
        for (PendingStrip& strip : cascade.m_fromX)
        {
            strip.m_active = false;
        }
        for (PendingStrip& strip : cascade.m_fromY)
        {
            strip.m_active = false;
        }
    }

    void CloudVolumeState::RequestFullRebuild()
    {
        m_configured = true;
        for (Cascade& cascade : m_cascades)
        {
            cascade.m_rebuildRow = 0;
            DeactivatePending(cascade);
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

    void CloudVolumeState::EnqueuePending(AZStd::array<PendingStrip, PendingStripsPerAxis>& strips, int32_t lo, int32_t hi,
        int32_t windowMinLong, int32_t windowMaxLong)
    {
        for (PendingStrip& strip : strips)
        {
            if (!strip.m_active)
            {
                strip.m_active = true;
                strip.m_min = lo;
                strip.m_max = hi;
                // Пересчитанного отрезка нет.
                strip.m_doneLo = windowMaxLong;
                strip.m_doneHi = windowMinLong;
                return;
            }
        }
        // Очередь заполнена: полосу сливают с последней. Пересчитанный
        // отрезок сбрасывают: вошедшие клетки этой полосы лежат и в уже
        // пройденных рядах.
        PendingStrip& last = strips[PendingStripsPerAxis - 1];
        last.m_min = AZStd::min(last.m_min, lo);
        last.m_max = AZStd::max(last.m_max, hi);
        last.m_doneLo = windowMaxLong;
        last.m_doneHi = windowMinLong;
    }

    void CloudVolumeState::TakePendingStrips(AZStd::array<PendingStrip, PendingStripsPerAxis>& strips, int32_t windowMinLong,
        int32_t windowMinShort, uint32_t maxRows, bool alongX, AZ::Vector4& outRect)
    {
        outRect = AZ::Vector4::CreateZero();
        const int32_t blockCells = static_cast<int32_t>(BlockCells);
        const int32_t windowMaxLong = windowMinLong + static_cast<int32_t>(GridSize);
        const int32_t windowMaxShort = windowMinShort + static_cast<int32_t>(GridSize);

        // За кадр берут одну полосу оси: прямоугольник обновления совпадает
        // с полосой. Объединение нескольких полос накрыло бы и клетки между
        // ними, и проход собрал бы их заново.
        for (PendingStrip& strip : strips)
        {
            if (!strip.m_active)
            {
                continue;
            }
            // Клетки, ушедшие за окно, больше не нужны.
            const int32_t lo = AZStd::max(strip.m_min, windowMinShort);
            const int32_t hi = AZStd::min(strip.m_max, windowMaxShort);
            if (lo >= hi)
            {
                strip.m_active = false;
                continue;
            }
            int32_t firstBlock = 0;
            int32_t lastBlock = 0;
            BlockSpan(lo, hi, windowMinShort, firstBlock, lastBlock);

            // Верхний промежуток: от дальнего края окна вниз до
            // пересчитанного отрезка. Нижний - от низа окна вверх до него:
            // окно уходит в обе стороны, и клетки входят с любой стороны.
            const int32_t topGap = AZStd::max(windowMaxLong - strip.m_doneHi, 0) / blockCells;
            const int32_t bottomGap = AZStd::max(strip.m_doneLo - windowMinLong, 0) / blockCells;
            int32_t minLong = windowMaxLong;
            int32_t maxLong = windowMinLong;
            uint32_t rowsLeft = maxRows;

            // Берёт ряды промежутка в пределах остатка ряда на кадр.
            // Возвращает true, когда промежуток закрыт полностью.
            const auto takeGap = [&](int32_t gapRows, int32_t startCell, bool downward, int32_t& doneEdge)
            {
                const uint32_t rows = AZStd::min(static_cast<uint32_t>(gapRows), rowsLeft);
                if (rows == 0)
                {
                    return gapRows == 0;
                }
                rowsLeft -= rows;
                const int32_t cellCount = static_cast<int32_t>(rows) * blockCells;
                const int32_t rowStart = downward ? startCell - cellCount : startCell;
                minLong = AZStd::min(minLong, rowStart);
                maxLong = AZStd::max(maxLong, rowStart + cellCount);
                doneEdge = downward ? rowStart : rowStart + cellCount;
                return rows >= static_cast<uint32_t>(gapRows);
            };

            // Сначала дальний край: клетки, которые камера покидает,
            // влияют на кадр меньше всего, и их пересчитывают последними.
            const bool topDone = takeGap(topGap, windowMaxLong, true, strip.m_doneHi);
            const bool bottomDone = topDone && takeGap(bottomGap, windowMinLong, false, strip.m_doneLo);
            if (topDone && bottomDone)
            {
                strip.m_active = false;
            }

            if (minLong < maxLong)
            {
                const float s0 = static_cast<float>(firstBlock * blockCells);
                const float s1 = static_cast<float>(lastBlock * blockCells);
                const float l0 = static_cast<float>(minLong - windowMinLong);
                const float l1 = static_cast<float>(maxLong - windowMinLong);
                outRect = alongX
                    ? AZ::Vector4(l0, s0, l1 - l0, s1 - s0)
                    : AZ::Vector4(s0, l0, s1 - s0, l1 - l0);
            }
            break;
        }
    }

    void CloudVolumeState::Update(const AZ::Vector3& cameraPositionKm, float deltaTimeSec, uint32_t maxVoxelsPerFrame,
        CloudVolumeFrame& outFrame)
    {
        m_windOffsetKm += m_windVectorKmPerSec * deltaTimeSec;
        outFrame.m_windOffsetKm = m_windOffsetKm;
        ++m_frameCount;

        uint32_t sliceOffset = 0;
        // Бюджет делят поровну между каскадами с работой. Общий счётчик
        // отдавал весь бюджет первому каскаду, а остальные ждали кадра;
        // минимум в ряд блоков тогда превышал бюджет кратно.
        const uint32_t cascadeBudget = AZStd::max(maxVoxelsPerFrame / CascadeCount, 1u);
        int32_t minX = static_cast<int32_t>(GridSize);
        int32_t minY = static_cast<int32_t>(GridSize);
        int32_t maxX = -1;
        int32_t maxY = -1;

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
                // блоку. Бюджет кадра - доля каждого каскада; каскад берёт
                // минимум один ряд блоков, иначе дорогой первый каскад
                // стоит на месте.
                const uint32_t voxelsPerRow = GridSize * slices * CellCost[index];
                const uint32_t budgetRows = cascadeBudget / voxelsPerRow;
                const uint32_t rows = AZStd::max(AZStd::min(
                    static_cast<uint32_t>(gridSize - cascade.m_rebuildRow), budgetRows), BlockCells);
                if (rows > 0)
                {
                    rectA = AZ::Vector4(0.0f, static_cast<float>(cascade.m_rebuildRow),
                        static_cast<float>(GridSize), static_cast<float>(rows));
                }
                cascade.m_rebuildRow += static_cast<int32_t>(rows);
                DeactivatePending(cascade);
            }
            else
            {
                // Вошедшие клетки: клетка, вошедшая спереди, занимает
                // тексель клетки, ушедшей назад.
                if (shiftX != 0)
                {
                    // Полоса вошла по X и тянется по Y: берут все ряды Y.
                    const int32_t lo = shiftX > 0 ? windowMinX + gridSize - shiftX : windowMinX;
                    EnqueuePending(cascade.m_fromX, lo, lo + AZStd::abs(shiftX), windowMinY, windowMinY + gridSize);
                }
                if (shiftY != 0)
                {
                    const int32_t lo = shiftY > 0 ? windowMinY + gridSize - shiftY : windowMinY;
                    EnqueuePending(cascade.m_fromY, lo, lo + AZStd::abs(shiftY), windowMinX, windowMinX + gridSize);
                }
                // Дорогой каскад берёт ряд раз в несколько кадров: цена
                // ряда не зависит от бюджета вокселей.
                const uint32_t rowFrames = PendingRowFrames[index];
                const uint32_t maxRows = (m_frameCount % rowFrames) == 0 ? PendingRowsPerFrame[index] : 0u;
                TakePendingStrips(cascade.m_fromX, windowMinY, windowMinX, maxRows, true, rectA);
                TakePendingStrips(cascade.m_fromY, windowMinX, windowMinY, maxRows, false, rectB);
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
