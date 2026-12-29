#include "core/LineDetector.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <vector>

static bool debugDetector()
{
    static const bool enabled = std::getenv("ET_LINEDETECT_DEBUG") != nullptr;
    return enabled;
}

static void debugLog(const char *format, ...)
{
    if (!debugDetector())
        return;
    va_list arguments;
    va_start(arguments, format);
    std::vfprintf(stdout, format, arguments);
    std::fputc('\n', stdout);
    std::fflush(stdout);
    va_end(arguments);
}

namespace et {
namespace {

constexpr int kMaxWorkingWidth = 1600;
constexpr double kRowInkRatio = 0.002;
constexpr double kWordGapRatio = 0.9;
constexpr double kMinBandHeight = 6.0;
constexpr double kMaxBandHeightRatio = 0.25;
constexpr int kMaxRegions = 300;

int otsuThreshold(const QImage &gray)
{
    int histogram[256] = {0};
    const int height = gray.height();
    const int width = gray.width();
    for (int y = 0; y < height; ++y) {
        const uchar *line = gray.constScanLine(y);
        for (int x = 0; x < width; ++x)
            ++histogram[line[x]];
    }

    const double total = static_cast<double>(width) * height;
    double sum = 0.0;
    for (int i = 0; i < 256; ++i)
        sum += i * histogram[i];

    double sumBackground = 0.0;
    double weightBackground = 0.0;
    double bestVariance = -1.0;
    int threshold = 127;
    for (int i = 0; i < 256; ++i) {
        weightBackground += histogram[i];
        if (weightBackground <= 0.0)
            continue;
        const double weightForeground = total - weightBackground;
        if (weightForeground <= 0.0)
            break;
        sumBackground += i * histogram[i];
        const double meanBackground = sumBackground / weightBackground;
        const double meanForeground = (sum - sumBackground) / weightForeground;
        const double variance = weightBackground * weightForeground
                                * (meanBackground - meanForeground) * (meanBackground - meanForeground);
        if (variance > bestVariance) {
            bestVariance = variance;
            threshold = i;
        }
    }
    return threshold;
}

struct Mask {
    std::vector<uchar> ink;
    int width = 0;
    int height = 0;
};

/// Construye una máscara de tinta combinando el umbral global (mantiene el
/// interior de los trazos) con un umbral local (resuelve fondos con luz
/// desigual, como bocadillos y fotos).
Mask buildMask(const QImage &gray, const std::vector<quint64> &integral, int window, int globalThreshold,
               bool lightText)
{
    Mask mask;
    mask.width = gray.width();
    mask.height = gray.height();
    mask.ink.assign(static_cast<size_t>(mask.width) * mask.height, 0);

    const int half = window / 2;
    const int contrast = 14;

    for (int y = 0; y < mask.height; ++y) {
        const uchar *line = gray.constScanLine(y);
        const int y0 = std::max(0, y - half);
        const int y1 = std::min(mask.height - 1, y + half);
        uchar *out = &mask.ink[static_cast<size_t>(y) * mask.width];
        for (int x = 0; x < mask.width; ++x) {
            const int x0 = std::max(0, x - half);
            const int x1 = std::min(mask.width - 1, x + half);
            const quint64 area = static_cast<quint64>(x1 - x0 + 1) * (y1 - y0 + 1);
            const quint64 sum = integral[(y1 + 1) * (mask.width + 1) + (x1 + 1)]
                                - integral[(y0) * (mask.width + 1) + (x1 + 1)]
                                - integral[(y1 + 1) * (mask.width + 1) + (x0)]
                                + integral[(y0) * (mask.width + 1) + (x0)];
            const double localMean = static_cast<double>(sum) / static_cast<double>(area);
            const int value = line[x];
            const bool ink = lightText
                                 ? (value > globalThreshold || value > localMean + contrast)
                                 : (value < globalThreshold || value < localMean - contrast);
            out[x] = ink ? 1 : 0;
        }
    }
    return mask;
}

struct Band {
    int top = 0;
    int bottom = 0;
};

QVector<DetectedLine> detectInMask(const Mask &mask, double scale, double minBandHeight)
{
    QVector<DetectedLine> lines;
    const int width = mask.width;
    const int height = mask.height;
    if (width < 8 || height < 8)
        return lines;

    std::vector<int> rowCounts(height, 0);
    const int minRowInk = std::max(2, static_cast<int>(width * kRowInkRatio));
    for (int y = 0; y < height; ++y) {
        int count = 0;
        const uchar *row = &mask.ink[static_cast<size_t>(y) * width];
        for (int x = 0; x < width; ++x)
            count += row[x];
        rowCounts[y] = count;
    }

    std::vector<Band> bands;
    int bandTop = -1;
    int lastActive = -1;
    // Gap pequeño: une trazos rotos dentro de una línea, pero no une dos líneas
    // de texto distintas (que suelen separarse por varios píxeles).
    const int mergeGap = std::max(1, static_cast<int>(height * 0.0015));
    for (int y = 0; y < height; ++y) {
        const bool active = rowCounts[y] >= minRowInk;
        if (active) {
            if (bandTop < 0)
                bandTop = y;
            lastActive = y;
        } else if (bandTop >= 0 && y - lastActive > mergeGap) {
            bands.push_back({bandTop, lastActive});
            bandTop = -1;
        }
    }
    if (bandTop >= 0)
        bands.push_back({bandTop, lastActive});

    // Parte bandas que mezclan varias líneas: busca valles de tinta dentro de
    // una banda alta y corta solo si ambos trozos parecen líneas reales.
    std::vector<Band> splitBands;
    for (const Band &band : bands) {
        const int bandHeight = band.bottom - band.top + 1;
        if (bandHeight < static_cast<int>(minBandHeight * 2.2)) {
            splitBands.push_back(band);
            continue;
        }
        const int valleyInk = std::max(1, minRowInk / 3);
        const int minPiece = std::max(2, static_cast<int>(minBandHeight));
        int pieceTop = band.top;
        int zeroRunStart = -1;
        int zeroRun = 0;
        bool splitDone = false;
        for (int y = band.top; y <= band.bottom + 1; ++y) {
            const bool low = (y > band.bottom) || (rowCounts[y] < valleyInk);
            if (low) {
                if (zeroRun == 0)
                    zeroRunStart = y;
                ++zeroRun;
            } else {
                if (zeroRun >= 1 && zeroRunStart > pieceTop) {
                    const int topPiece = zeroRunStart - pieceTop;
                    const int bottomPiece = band.bottom - y + 1;
                    if (topPiece >= minPiece && bottomPiece >= minPiece) {
                        long long topInk = 0;
                        for (int r = pieceTop; r < zeroRunStart; ++r)
                            topInk += rowCounts[r];
                        const int bottomRows = band.bottom - y + 1;
                        if (topInk > minRowInk * 2 && bottomRows >= minPiece) {
                            splitBands.push_back({pieceTop, zeroRunStart - 1});
                            pieceTop = y;
                            splitDone = true;
                        }
                    }
                }
                zeroRun = 0;
            }
        }
        if (!splitDone) {
            splitBands.push_back(band);
        } else {
            if (band.bottom - pieceTop + 1 >= minPiece)
                splitBands.push_back({pieceTop, band.bottom});
            else if (!splitBands.empty())
                splitBands.back().bottom = band.bottom;
        }
    }
    bands = std::move(splitBands);

    const double maxBandHeight = height * kMaxBandHeightRatio;

    for (const Band &band : bands) {
        const int bandHeight = band.bottom - band.top + 1;
        if (bandHeight < minBandHeight || bandHeight > maxBandHeight)
            continue;

        // Densidad media de tinta de la banda: descarta fotografía y sombras.
        long long bandInk = 0;
        std::vector<int> columnCounts(width, 0);
        for (int y = band.top; y <= band.bottom; ++y) {
            const uchar *row = &mask.ink[static_cast<size_t>(y) * width];
            for (int x = 0; x < width; ++x) {
                columnCounts[x] += row[x];
                bandInk += row[x];
            }
        }
        const double density = static_cast<double>(bandInk) / (static_cast<double>(width) * bandHeight);
        if (density < 0.01 || density > 0.55) {
            debugLog("banda y=%d..%d alto=%d descartada por densidad %.4f", band.top, band.bottom,
                     bandHeight, density);
            continue;
        }

        const double maxWordGap = std::max(4.0, bandHeight * kWordGapRatio);
        int runStart = -1;
        int lastInkColumn = -1;
        for (int x = 0; x <= width; ++x) {
            const bool hasInk = x < width && columnCounts[x] > 0;
            if (hasInk) {
                if (runStart < 0)
                    runStart = x;
                lastInkColumn = x;
            } else if (runStart >= 0) {
                int nextInk = -1;
                for (int probe = x; probe < width && probe - lastInkColumn <= maxWordGap; ++probe) {
                    if (columnCounts[probe] > 0) {
                        nextInk = probe;
                        break;
                    }
                }
                const bool closeNextInk = nextInk >= 0 && (nextInk - lastInkColumn) <= maxWordGap;
                if (!closeNextInk) {
                    const int segmentWidth = lastInkColumn - runStart + 1;
                    long long segmentInk = 0;
                    for (int column = runStart; column <= lastInkColumn; ++column)
                        segmentInk += columnCounts[column];
                    const double segmentDensity =
                        static_cast<double>(segmentInk) / (static_cast<double>(segmentWidth) * bandHeight);
                    const double segmentRatio = static_cast<double>(segmentWidth) / width;
                    debugLog("segmento x=%d..%d alto=%d ancho=%d densidad=%.3f ratio=%.3f", runStart,
                             lastInkColumn, bandHeight, segmentWidth, segmentDensity, segmentRatio);
                    if (segmentWidth >= 6 && segmentRatio <= 0.92 && segmentDensity >= 0.03
                        && segmentDensity <= 0.8) {
                        DetectedLine line;
                        line.rect = QRectF(QPointF(runStart / scale, band.top / scale),
                                           QPointF((lastInkColumn + 1) / scale, (band.bottom + 1) / scale))
                                        .normalized();
                        lines.append(line);
                    }
                    runStart = -1;
                }
            }
        }
    }
    return lines;
}

bool sameRegion(const QRectF &a, const QRectF &b)
{
    return intersectionOverlap(a, b) > 0.4;
}

} // namespace

double intersectionOverlap(const QRectF &a, const QRectF &b)
{
    const QRectF intersection = a.intersected(b);
    if (intersection.isEmpty())
        return 0.0;
    const double intersectionArea = intersection.width() * intersection.height();
    const double unionArea = a.width() * a.height() + b.width() * b.height() - intersectionArea;
    if (unionArea <= 0.0)
        return 0.0;
    return intersectionArea / unionArea;
}

QVector<DetectedLine> detectTextLines(const QImage &image)
{
    QVector<DetectedLine> lines;
    if (image.isNull())
        return lines;

    QImage source = image.convertToFormat(QImage::Format_Grayscale8);
    double scale = 1.0;
    if (source.width() > kMaxWorkingWidth) {
        scale = static_cast<double>(kMaxWorkingWidth) / source.width();
        source = source.scaledToWidth(kMaxWorkingWidth, Qt::SmoothTransformation);
    }

    const int width = source.width();
    const int height = source.height();
    if (width < 8 || height < 8)
        return lines;

    const int globalThreshold = otsuThreshold(source);

    // Imagen integral para la media local.
    std::vector<quint64> integral(static_cast<size_t>(width + 1) * (height + 1), 0);
    for (int y = 0; y < height; ++y) {
        const uchar *line = source.constScanLine(y);
        quint64 rowSum = 0;
        for (int x = 0; x < width; ++x) {
            rowSum += line[x];
            integral[(y + 1) * (width + 1) + (x + 1)] =
                integral[y * (width + 1) + (x + 1)] + rowSum;
        }
    }

    const int window = std::max(15, (std::min(width, height) / 24) | 1);
    const double minBandHeight = std::max(6.0, height * 0.006);

    const QVector<DetectedLine> darkLines =
        detectInMask(buildMask(source, integral, window, globalThreshold, false), scale, minBandHeight);
    const QVector<DetectedLine> lightLines =
        detectInMask(buildMask(source, integral, window, globalThreshold, true), scale, minBandHeight);

    debugLog("detector: %dx%d escala=%.3f otsu=%d ventana=%d oscuras=%lld claras=%lld", width, height,
             scale, globalThreshold, window, static_cast<long long>(darkLines.size()),
             static_cast<long long>(lightLines.size()));

    for (const DetectedLine &line : darkLines)
        lines.append(line);
    for (const DetectedLine &line : lightLines) {
        bool duplicate = false;
        for (const DetectedLine &existing : lines) {
            if (sameRegion(existing.rect, line.rect)) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
            lines.append(line);
    }

    std::sort(lines.begin(), lines.end(), [](const DetectedLine &a, const DetectedLine &b) {
        if (std::abs(a.rect.top() - b.rect.top()) > a.rect.height() * 0.6)
            return a.rect.top() < b.rect.top();
        return a.rect.left() < b.rect.left();
    });

    if (lines.size() > kMaxRegions)
        lines.resize(kMaxRegions);
    return lines;
}

} // namespace et
