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
        AZStd::array<CloudVolumeCascadeFrame, 7> m_cascades;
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
    //
    // Каскады 0-3 - объём плотности. Каскады 4-6 - плоская карта
    // дальних облаков: в слое 0 каскада средняя непрозрачность колонки
    // слоя, в слое 1 - доля высоты вершины облака. Непрозрачность
    // усредняют по подвыборкам колонок: экспонента средней плотности
    // делает непрозрачной всю даль.
    class CloudVolumeState
    {
    public:
        static constexpr uint32_t CascadeCount = 7;
        static constexpr uint32_t VolumeCascadeCount = 4;
        static constexpr uint32_t GridSize = 512;
        static constexpr uint32_t TotalSlices = 144;
        // Сторона блока в клетках. Группа потоков сборки считает один блок
        // и пишет его максимум в сетку занятости; окно кратно блоку.
        static constexpr uint32_t BlockCells = 8;
        static constexpr uint32_t CoarseGridSize = GridSize / BlockCells;
        static constexpr uint32_t CoarseSliceCount = 18;
        // Нижняя граница полосы первого каскада, км. Полоса каскада i
        // кончается на FirstBandKm * 2^(i+1) - это половина ширины окна.
        static constexpr float FirstBandKm = 10.0f;
        static constexpr float HeightMarginKm = 0.05f;
        static constexpr AZStd::array<uint32_t, CascadeCount> MaxSlices{ 64, 32, 16, 8, 8, 8, 8 };
        // Цена клетки в отсчётах плотности относительно вокселя объёма.
        // Тексель карты считает 16 или 64 колонки по 8 отсчётов.
        static constexpr AZStd::array<uint32_t, CascadeCount> CellCost{ 1, 1, 1, 1, 2, 8, 8 };
        // Тексели карты дальних облаков, км. Окна - 320, 1280 и 5120 км:
        // ближняя карта перекрывает полосу перехода от объёма на 120-160
        // км, дальняя доходит до края слоя с высоты 50 км.
        static constexpr AZStd::array<float, CascadeCount - VolumeCascadeCount> FlatTexelKm{ 0.625f, 2.5f, 10.0f };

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
            if (cascade >= VolumeCascadeCount)
            {
                return FlatTexelKm[cascade - VolumeCascadeCount];
            }
            return 4.0f * FirstBandKm * static_cast<float>(1u << cascade) / static_cast<float>(GridSize);
        }

    private:
        // Вошедшая полоса окна. Диапазон вошедших клеток по короткой оси -
        // в абсолютных клетках [m_min, m_max). По длинной оси полоса
        // занимает всё окно; m_doneLo и m_doneHi - границы уже
        // пересчитанного отрезка в абсолютных клетках. Пустой отрезок:
        // m_doneLo > m_doneHi.
        struct PendingStrip
        {
            bool m_active = false;
            int32_t m_min = 0;
            int32_t m_max = 0;
            int32_t m_doneLo = 0;
            int32_t m_doneHi = 0;
        };

        // Полос в очереди по каждой оси. При скоростном полёте полосы
        // входят чаще, чем их пересчитывают, и каждая новая полоса
        // получала отдельный отрезок очереди.
        static constexpr uint32_t PendingStripsPerAxis = 8;

        // Рядов блоков полосы за кадр по каскадам. Цена ряда растёт с
        // ценой отсчёта: объёмные каскады читают предфильтрованный воксель,
        // а тексель плоской карты считает 128 (ближняя) или 512 (средняя
        // и дальняя) полных отсчётов плотности с эрозией. Ряд каскада 0
        // стоит около 0.5 мс GPU, каскада 4 - 2 мс, каскада 5 - 4 мс,
        // каскада 6 - 16 мс.
        static constexpr AZStd::array<uint32_t, CascadeCount> PendingRowsPerFrame{ 3, 3, 3, 3, 1, 1, 1 };
        // Кадров между рядами дорогих каскадов: ряд дешёвых каскадов берут
        // каждый кадр. Полоса из 64 рядов каскада 4 готовится за 128
        // кадров (2.1 с) - быстрее, чем камера истратителя пересекает
        // его блок в 5 км; каскада 5 - за 512 кадров (8.5 с) при блоке
        // 20 км; каскада 6 - за 2048 кадров (34 с) при блоке 80 км.
        static constexpr AZStd::array<uint32_t, CascadeCount> PendingRowFrames{ 1, 1, 1, 1, 2, 8, 32 };

        struct Cascade
        {
            int32_t m_windowMinX = 0;
            int32_t m_windowMinY = 0;
            // Первая строка окна, которую ещё не перестроили.
            int32_t m_rebuildRow = 0;
            // m_fromX - полосы, вошедшие по оси X (тянутся по Y).
            AZStd::array<PendingStrip, PendingStripsPerAxis> m_fromX;
            AZStd::array<PendingStrip, PendingStripsPerAxis> m_fromY;
        };

        // Очищает очередь полос каскада.
        static void DeactivatePending(Cascade& cascade);

        // Добавляет полосу в очередь. windowMinLong и windowMaxLong -
        // границы окна по длинной оси полосы на момент добавления. Когда
        // очередь заполнена, полосу сливают с последней: диапазон по
        // короткой оси расширяют, а пересчитанный отрезок сбрасывают.
        void EnqueuePending(AZStd::array<PendingStrip, PendingStripsPerAxis>& strips, int32_t lo, int32_t hi,
            int32_t windowMinLong, int32_t windowMaxLong);

        // Пересчитывает полосы очереди в пределах ряда кадров и числа
        // рядов. Ряды идут от дальнего края окна к пересчитанному отрезку.
        // outRect - объединение обновлённых рядов.
        void TakePendingStrips(AZStd::array<PendingStrip, PendingStripsPerAxis>& strips, int32_t windowMinLong,
            int32_t windowMinShort, uint32_t maxRows, bool alongX, AZ::Vector4& outRect);

        // Счётчик кадров для интервала между рядами дорогих каскадов.
        uint32_t m_frameCount = 0;

        AZStd::array<Cascade, CascadeCount> m_cascades;
        AZ::Vector3 m_windOffsetKm = AZ::Vector3::CreateZero();
        AZ::Vector3 m_windVectorKmPerSec = AZ::Vector3::CreateZero();
        float m_heightBaseKm = 0.0f;
        float m_heightKm = 1.0f;
        bool m_configured = false;
    };
} // namespace VolumetricClouds
