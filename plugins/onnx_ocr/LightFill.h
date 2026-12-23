#pragma once

#include <QImage>
#include <QPoint>
#include <QVector>

#include <algorithm>
#include <vector>

namespace et {
namespace detail {

/// Máscara de la tinta clara interior de un rótulo de cómic.
///
/// Muchos rótulos y onomatopeyas llevan relleno blanco con un contorno negro
/// grueso sobre un fondo de color. En gris, el contorno y el fondo se mezclan
/// y el OCR lee manchas. Esta máscara deja en negro solo los píxeles claros
/// que no tocan el borde del recorte: así se descartan globos y bordes blancos,
/// y las letras quedan limpias para el modelo.
///
/// Con `keepClippedGlyphs` también se conservan las letras cuyo relleno claro
/// fue cortado por el borde de un recorte ajustado (la H de «HELP!» pegada al
/// margen). Se reconocen porque casi todo su contorno da con el trazo oscuro y
/// solo una parte pequeña toca el borde; un globo o un fondo blanco no tienen
/// ese contorno alrededor.
inline QImage lightFillBinary(const QImage &crop, bool keepClippedGlyphs = false)
{
    if (crop.isNull())
        return QImage();
    const QImage rgb = crop.convertToFormat(QImage::Format_RGB32);
    const int width = rgb.width();
    const int height = rgb.height();
    const int total = width * height;
    QImage light(width, height, QImage::Format_Grayscale8);
    light.fill(0);
    int lightCount = 0;
    for (int y = 0; y < height; ++y) {
        const QRgb *source = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        uchar *target = light.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const QRgb pixel = source[x];
            if (std::min({qRed(pixel), qGreen(pixel), qBlue(pixel)}) >= 235) {
                target[x] = 255;
                ++lightCount;
            }
        }
    }
    if (lightCount * 100 < total * 2 || lightCount * 100 > total * 70)
        return QImage();

    // Componentes conexos de píxeles claros. Un componente que no toca el borde
    // es tinta interior (letra). Uno que toca el borde es fondo, salvo que sea
    // una letra cortada por el recorte: contorno oscuro alrededor y contacto
    // corto con el borde.
    // El borde del relleno claro pasa por un halo de antialias gris antes del
    // contorno negro: se busca el contorno en una ventana de 3x3 alrededor del
    // píxel vecino, no solo en él.
    const auto isDark = [&rgb, width, height](int x, int y) {
        for (int ny = std::max(0, y - 1); ny <= std::min(height - 1, y + 1); ++ny) {
            const QRgb *row = reinterpret_cast<const QRgb *>(rgb.constScanLine(ny));
            for (int nx = std::max(0, x - 1); nx <= std::min(width - 1, x + 1); ++nx) {
                const QRgb pixel = row[nx];
                if (std::max({qRed(pixel), qGreen(pixel), qBlue(pixel)}) < 100)
                    return true;
            }
        }
        return false;
    };
    std::vector<int> labels(static_cast<size_t>(total), -1);
    std::vector<int> stack;
    stack.reserve(static_cast<size_t>(total));
    QVector<uchar> keep(1, 0);
    int nextLabel = 0;
    for (int y = 0; y < height; ++y) {
        const uchar *row = light.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            const int start = y * width + x;
            if (row[x] != 255 || labels[start] != -1)
                continue;
            // Pila de pares (índice) con etiqueta por índice.
            const int label = nextLabel++;
            keep.append(0);
            labels[start] = label;
            stack.clear();
            stack.push_back(start);
            int left = x;
            int right = x;
            int top = y;
            int bottom = y;
            int pixels = 0;
            int borderEdges = 0;
            int darkEdges = 0;
            int otherEdges = 0;
            while (!stack.empty()) {
                const int index = stack.back();
                stack.pop_back();
                ++pixels;
                const int cx = index % width;
                const int cy = index / width;
                left = std::min(left, cx);
                right = std::max(right, cx);
                top = std::min(top, cy);
                bottom = std::max(bottom, cy);
                const auto visit = [&](int nx, int ny, bool oob) {
                    if (oob) {
                        ++borderEdges;
                        return;
                    }
                    const int next = ny * width + nx;
                    if (light.constScanLine(ny)[nx] == 255) {
                        if (labels[next] == -1) {
                            labels[next] = label;
                            stack.push_back(next);
                        }
                        return;
                    }
                    if (isDark(nx, ny))
                        ++darkEdges;
                    else
                        ++otherEdges;
                };
                visit(cx - 1, cy, cx == 0);
                visit(cx + 1, cy, cx + 1 == width);
                visit(cx, cy - 1, cy == 0);
                visit(cx, cy + 1, cy + 1 == height);
            }
            const bool touchesBorder = borderEdges > 0;
            bool kept = !touchesBorder;
            if (!kept && keepClippedGlyphs) {
                const int boundary = borderEdges + darkEdges + otherEdges;
                const int nonBorder = darkEdges + otherEdges;
                const int boxWidth = right - left + 1;
                const int boxHeight = bottom - top + 1;
                const bool glyphSize = boxHeight * 100 >= height * 15
                                       && boxHeight * 100 <= height * 93
                                       && boxWidth * 100 <= width * 75
                                       && pixels * 100 <= total * 35;
                const bool mostlyOutline = nonBorder > 0
                                           && darkEdges * 100 >= nonBorder * 55;
                const bool shortContact = boundary > 0
                                          && borderEdges * 100 <= boundary * 45;
                kept = glyphSize && mostlyOutline && shortContact;
            }
            keep[label] = kept ? 1 : 0;
        }
    }

    QImage binary(width, height, QImage::Format_Grayscale8);
    int interior = 0;
    for (int y = 0; y < height; ++y) {
        const uchar *source = light.constScanLine(y);
        uchar *target = binary.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const int index = y * width + x;
            const bool ink = source[x] == 255 && labels[index] >= 0
                             && keep[labels[index]] != 0;
            target[x] = ink ? 0 : 255;
            if (ink)
                ++interior;
        }
    }
    if (interior * 100 < total * 2)
        return QImage();
    return binary;
}

} // namespace detail
} // namespace et
