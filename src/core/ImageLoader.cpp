#include "core/ImageLoader.h"

#include <QColor>
#include <QPainter>
#include <algorithm>
#include <cmath>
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

} // namespace et
