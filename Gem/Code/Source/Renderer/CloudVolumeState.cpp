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
                cascade.m_rebuildRow = 0;
                m_configured = true;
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
                // самый дорогой.
                const uint32_t voxelsPerRow = GridSize * slices;
                const uint32_t budgetRows = (voxelsLeft / voxelsPerRow / BlockCells) * BlockCells;
                const uint32_t rows = AZStd::max(BlockCells, AZStd::min(
                    static_cast<uint32_t>(gridSize - cascade.m_rebuildRow), budgetRows));
                rectA = AZ::Vector4(0.0f, static_cast<float>(cascade.m_rebuildRow),
                    static_cast<float>(GridSize), static_cast<float>(rows));
                cascade.m_rebuildRow += static_cast<int32_t>(rows);
                voxelsLeft = rows >= budgetRows ? 0u : voxelsLeft - rows * voxelsPerRow;
            }
            else
            {
                // Входящие полосы: клетка, вошедшая спереди, занимает
                // тексель клетки, ушедшей назад.
                if (shiftX > 0)
                {
                    rectA = AZ::Vector4(static_cast<float>(gridSize - shiftX), 0.0f,
                        static_cast<float>(shiftX), static_cast<float>(GridSize));
                }
                else if (shiftX < 0)
                {
                    rectA = AZ::Vector4(0.0f, 0.0f, static_cast<float>(-shiftX), static_cast<float>(GridSize));
                }
                if (shiftY > 0)
                {
                    rectB = AZ::Vector4(0.0f, static_cast<float>(gridSize - shiftY),
                        static_cast<float>(GridSize), static_cast<float>(shiftY));
                }
                else if (shiftY < 0)
                {
                    rectB = AZ::Vector4(0.0f, 0.0f, static_cast<float>(GridSize), static_cast<float>(-shiftY));
                }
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
