#include "core/ImageLoader.h"

#include <QColor>
#include <QPainter>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#if defined(Q_OS_WIN)
#include <windows.h>
#include <wincodec.h>
#endif

namespace et {
namespace {

#if defined(Q_OS_WIN)
/// Decodifica con Windows Imaging Component. Sirve para los formatos que el
/// Qt del proyecto no trae, como WebP.
QImage decodeWithWic(const QString &path)
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool releaseCom = SUCCEEDED(com);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE)
        return QImage();

    QImage result;
    IWICImagingFactory *factory = nullptr;
    IWICBitmapDecoder *decoder = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICFormatConverter *converter = nullptr;

    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IWICImagingFactory,
                                   reinterpret_cast<void **>(&factory)))) {
        const std::wstring wide = path.toStdWString();
        if (SUCCEEDED(factory->CreateDecoderFromFilename(
                wide.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder))
            && SUCCEEDED(decoder->GetFrame(0, &frame))
            && SUCCEEDED(factory->CreateFormatConverter(&converter))
            && SUCCEEDED(converter->Initialize(frame, GUID_WICPixelFormat32bppBGRA,
                                               WICBitmapDitherTypeNone, nullptr, 0.0,
                                               WICBitmapPaletteTypeCustom))) {
            UINT width = 0;
            UINT height = 0;
            if (SUCCEEDED(converter->GetSize(&width, &height)) && width > 0 && height > 0) {
                const UINT stride = width * 4;
                QImage image(int(width), int(height), QImage::Format_ARGB32);
                if (!image.isNull()
                    && SUCCEEDED(converter->CopyPixels(nullptr, stride, stride * height,
                                                       image.bits()))) {
                    result = image.copy();
                }
            }
        }
    }

    if (converter)
        converter->Release();
    if (frame)
        frame->Release();
    if (decoder)
        decoder->Release();
    if (factory)
        factory->Release();
    if (releaseCom)
        CoUninitialize();
    return result;
}
#endif

} // namespace

QImage loadImageFile(const QString &path)
{
    if (path.isEmpty())
        return QImage();
    QImage image(path);
    if (!image.isNull())
        return image;
#if defined(Q_OS_WIN)
    image = decodeWithWic(path);
#endif
    return image;
}

QImage cropBlockRegion(const QImage &source, const QRectF &rect, const QPolygonF &polygon,
                       int padding)
{
    if (source.isNull())
        return {};
    padding = std::max(0, padding);
    const OrientedBox box = orientedBox(rect, polygon);
    if (!box.isValid())
        return {};

    if (std::abs(box.angle) < 0.05) {
        const QRectF frame(QPointF(box.center.x() - box.width / 2.0,
                                   box.center.y() - box.height / 2.0),
                           QSizeF(box.width, box.height));
        const QRect area = frame.toAlignedRect().adjusted(-padding, -padding, padding, padding)
                               .intersected(source.rect());
        return area.isEmpty() ? QImage() : source.copy(area);
    }

    const double radians = box.angle * M_PI / 180.0;
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    const int outWidth = std::max(1, static_cast<int>(std::ceil(box.width)) + 2 * padding);
    const int outHeight = std::max(1, static_cast<int>(std::ceil(box.height)) + 2 * padding);

    // Color de fondo: mediana de una muestra a lo largo del marco, un poco por
    // fuera del texto. Así una viñeta clara no se rellena de blanco ni una
    // oscura de negro por defecto.
    std::vector<int> reds;
    std::vector<int> greens;
    std::vector<int> blues;
    const auto addSample = [&source, &reds, &greens, &blues](const QPointF &point) {
        const int x = qBound(0, qRound(point.x()), source.width() - 1);
        const int y = qBound(0, qRound(point.y()), source.height() - 1);
        const QColor color = source.pixelColor(x, y);
        reds.push_back(color.red());
        greens.push_back(color.green());
        blues.push_back(color.blue());
    };
    const double halfW = box.width / 2.0 + padding + 2.0;
    const double halfH = box.height / 2.0 + padding + 2.0;
    const QPointF u(c, s);
    const QPointF v(-s, c);
    for (int step = 0; step <= 12; ++step) {
        const double along = -halfW + 2.0 * halfW * (step + 0.5) / 13.0;
        const double across = -halfH + 2.0 * halfH * (step + 0.5) / 13.0;
        addSample(box.center + u * along + v * halfH);
        addSample(box.center + u * along - v * halfH);
        addSample(box.center + u * halfW + v * across);
        addSample(box.center - u * halfW + v * across);
    }
    auto medianOf = [](std::vector<int> &values) {
        if (values.empty())
            return 255;
        const size_t middle = values.size() / 2;
        std::nth_element(values.begin(), values.begin() + middle, values.end());
        return values[middle];
    };
    QColor background(medianOf(reds), medianOf(greens), medianOf(blues));

    QImage canvas(outWidth, outHeight, QImage::Format_RGB32);
    canvas.fill(background);

    // Transformación imagen original -> recorte enderezado. El centro del
    // marco cae en el centro del lienzo y los ejes del bloque son (c, s) y
    // (-s, c).
    const double tx = outWidth / 2.0 - c * box.center.x() - s * box.center.y();
    const double ty = outHeight / 2.0 + s * box.center.x() - c * box.center.y();
    const QTransform forward(c, -s, s, c, tx, ty);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.setTransform(forward);
    painter.drawImage(QPointF(0.0, 0.0), source);
    painter.end();
    return canvas;
}

QTransform deskewedToImageTransform(const QImage &deskewed, const OrientedBox &box)
{
    if (deskewed.isNull() || !box.isValid())
        return QTransform();
    const double radians = box.angle * M_PI / 180.0;
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    const double width = deskewed.width();
    const double height = deskewed.height();
    const double tx = box.center.x() - c * width / 2.0 + s * height / 2.0;
    const double ty = box.center.y() - s * width / 2.0 - c * height / 2.0;
    return QTransform(c, s, -s, c, tx, ty);
}

QImage enhanceForOcr(const QImage &source, bool enabled)
{
    if (!enabled || source.isNull())
        return source;

    // Trabajar en RGB32 para simplificar los filtros por píxel.
    QImage img = source.convertToFormat(QImage::Format_RGB32);
    if (img.isNull())
        return source;

    const int width = img.width();
    const int height = img.height();
    if (width < 2 || height < 2)
        return source;

    auto clampByte = [](int v) {
        return (uint8_t)qBound(0, v, 255);
    };

    // 1. Reducción de ruido suave: filtro gaussiano 3×3.
    {
        QImage blurred(width, height, QImage::Format_RGB32);
        const int kernel[3][3] = {{1, 2, 1}, {2, 4, 2}, {1, 2, 1}};
        for (int y = 0; y < height; ++y) {
            const QRgb *srcPrev = reinterpret_cast<const QRgb *>(img.constScanLine(qMax(0, y - 1)));
            const QRgb *srcCurr = reinterpret_cast<const QRgb *>(img.constScanLine(y));
            const QRgb *srcNext = reinterpret_cast<const QRgb *>(img.constScanLine(qMin(height - 1, y + 1)));
            QRgb *dst = reinterpret_cast<QRgb *>(blurred.scanLine(y));
            for (int x = 0; x < width; ++x) {
                int xr = qMax(0, x - 1);
                int xc = x;
                int xl = qMin(width - 1, x + 1);
                int r = 0, g = 0, b = 0, w = 0;
                for (int ky = -1; ky <= 1; ++ky) {
                    const QRgb *row = (ky == -1) ? srcPrev : (ky == 0 ? srcCurr : srcNext);
                    for (int kx = -1; kx <= 1; ++kx) {
                        int xi = (kx == -1) ? xr : (kx == 0 ? xc : xl);
                        int weight = kernel[ky + 1][kx + 1];
                        QRgb p = row[xi];
                        r += qRed(p) * weight;
                        g += qGreen(p) * weight;
                        b += qBlue(p) * weight;
                        w += weight;
                    }
                }
                dst[x] = qRgb(r / w, g / w, b / w);
            }
        }
        img = blurred;
    }

    // 2. Auto-contraste por canal: estira el histograma al rango completo.
    {
        int rMin = 255, rMax = 0, gMin = 255, gMax = 0, bMin = 255, bMax = 0;
        for (int y = 0; y < height; ++y) {
            const QRgb *row = reinterpret_cast<const QRgb *>(img.constScanLine(y));
            for (int x = 0; x < width; ++x) {
                QRgb p = row[x];
                rMin = qMin(rMin, qRed(p));
                rMax = qMax(rMax, qRed(p));
                gMin = qMin(gMin, qGreen(p));
                gMax = qMax(gMax, qGreen(p));
                bMin = qMin(bMin, qBlue(p));
                bMax = qMax(bMax, qBlue(p));
            }
        }
        const int rRange = qMax(1, rMax - rMin);
        const int gRange = qMax(1, gMax - gMin);
        const int bRange = qMax(1, bMax - bMin);
        for (int y = 0; y < height; ++y) {
            QRgb *row = reinterpret_cast<QRgb *>(img.scanLine(y));
            for (int x = 0; x < width; ++x) {
                QRgb p = row[x];
                int r = (qRed(p) - rMin) * 255 / rRange;
                int g = (qGreen(p) - gMin) * 255 / gRange;
                int b = (qBlue(p) - bMin) * 255 / bRange;
                row[x] = qRgb(clampByte(r), clampByte(g), clampByte(b));
            }
        }
    }

    // 3. Corrección de gamma: aclara las zonas medias si la imagen es oscura.
    {
        double sum = 0.0;
        for (int y = 0; y < height; ++y) {
            const QRgb *row = reinterpret_cast<const QRgb *>(img.constScanLine(y));
            for (int x = 0; x < width; ++x) {
                QRgb p = row[x];
                double lum = (0.299 * qRed(p) + 0.587 * qGreen(p) + 0.114 * qBlue(p)) / 255.0;
                sum += lum;
            }
        }
        double mean = sum / double(width * height);
        if (mean > 0.01 && mean < 0.99) {
            double gamma = std::log(0.5) / std::log(mean);
            gamma = qBound(0.6, gamma, 1.6);
            // tabla de gamma
            std::array<uint8_t, 256> table{};
            for (int i = 0; i < 256; ++i) {
                double v = std::pow(i / 255.0, gamma) * 255.0;
                table[i] = clampByte((int)std::round(v));
            }
            for (int y = 0; y < height; ++y) {
                QRgb *row = reinterpret_cast<QRgb *>(img.scanLine(y));
                for (int x = 0; x < width; ++x) {
                    QRgb p = row[x];
                    row[x] = qRgb(table[qRed(p)], table[qGreen(p)], table[qBlue(p)]);
                }
            }
        }
    }

    // 4. Ampliación 2× en regiones pequeñas (min lado < 80 px).
    if (width < 80 || height < 30) {
        img = img.scaled(width * 2, height * 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }

    // 5. Nitidez: máscara de desenfoque (unsharp mask).
    {
        const int w2 = img.width();
        const int h2 = img.height();
        QImage blurred(w2, h2, QImage::Format_RGB32);
        const int kernel[3][3] = {{1, 2, 1}, {2, 4, 2}, {1, 2, 1}};
        for (int y = 0; y < h2; ++y) {
            const QRgb *srcPrev = reinterpret_cast<const QRgb *>(img.constScanLine(qMax(0, y - 1)));
            const QRgb *srcCurr = reinterpret_cast<const QRgb *>(img.constScanLine(y));
            const QRgb *srcNext = reinterpret_cast<const QRgb *>(img.constScanLine(qMin(h2 - 1, y + 1)));
            QRgb *dst = reinterpret_cast<QRgb *>(blurred.scanLine(y));
            for (int x = 0; x < w2; ++x) {
                int xr = qMax(0, x - 1);
                int xc = x;
                int xl = qMin(w2 - 1, x + 1);
                int r = 0, g = 0, b = 0, w = 0;
                for (int ky = -1; ky <= 1; ++ky) {
                    const QRgb *row = (ky == -1) ? srcPrev : (ky == 0 ? srcCurr : srcNext);
                    for (int kx = -1; kx <= 1; ++kx) {
                        int xi = (kx == -1) ? xr : (kx == 0 ? xc : xl);
                        int weight = kernel[ky + 1][kx + 1];
                        QRgb p = row[xi];
                        r += qRed(p) * weight;
                        g += qGreen(p) * weight;
                        b += qBlue(p) * weight;
                        w += weight;
                    }
                }
                dst[x] = qRgb(r / w, g / w, b / w);
            }
        }
        for (int y = 0; y < h2; ++y) {
            QRgb *row = reinterpret_cast<QRgb *>(img.scanLine(y));
            const QRgb *brow = reinterpret_cast<const QRgb *>(blurred.constScanLine(y));
            for (int x = 0; x < w2; ++x) {
                int r = qRed(row[x]) + (qRed(row[x]) - qRed(brow[x]));
                int g = qGreen(row[x]) + (qGreen(row[x]) - qGreen(brow[x]));
                int b = qBlue(row[x]) + (qBlue(row[x]) - qBlue(brow[x]));
                row[x] = qRgb(clampByte(r), clampByte(g), clampByte(b));
            }
        }
    }

    return img;
}

} // namespace et
