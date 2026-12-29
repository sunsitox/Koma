#include "DetEngine.h"

#include "LightFill.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QObject>
#include <QThread>
#include <QTransform>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <thread>
#include <vector>

namespace et {
namespace {

/// Lado máximo de cada baldosa. Se detecta por baldosas solapadas en lugar de
/// encoger la imagen completa: en una página alta (por ejemplo 1280x4400) el
/// texto de 40 px quedaría en 9 px y el modelo DB dejaría de verlo.
/// Lado máximo de una baldosa. Con 2048 una página de 1920 px entra en una
/// sola: se evita repetir el 20 % de solape y una inferencia entera.
constexpr int kTileMaxSide = 2048;
/// Lado al que se amplía cada baldosa antes de inferir. Es independiente del
/// tamaño de la baldosa: una baldosa grande no se reduce (el texto quedaría
/// más pequeño y el modelo lo perdería).
constexpr int kTileTargetSide = 1600;
/// Escala de la segunda pasada, solo para imágenes con texto diminuto.
constexpr int kDetailTargetSide = 2400;
/// A partir de este tamaño la página se detecta primero en vista general.
/// Recorrer 20 baldosas de 2048 px en una página de 52 MP cuesta decenas de
/// segundos y la mayoría son dibujo sin texto. La vista general encuentra el
/// texto grande y mediano (rótulos, bocadillos, marcas de agua) en una sola
/// pasada; el texto diminuto se puede leer después por región.
constexpr qint64 kOverviewMinPixels = 16000000;
constexpr int kOverviewTargetSide = 2400;
constexpr double kTileOverlap = 0.2;
constexpr int kSizeMultiple = 32;
constexpr float kThreshold = 0.22f;

/// Un hueco de palabra, medido entre las cajas ajustadas del modelo, equivale a
/// algo menos de dos alturas de caja; el margen entre bocadillos es mayor.
constexpr double kWordGapFactor = 1.9;
/// Pequeño margen de seguridad; el recorte final lo ajusta el plugin a la tinta.
constexpr double kLinePadY = 0.05;
constexpr double kLinePadX = 0.02;

QString defaultRuntimePath()
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/onnxruntime.dll");
}

QString defaultModelPath()
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/models/det.onnx");
}

float sigmoid(float value)
{
    return 1.0f / (1.0f + std::exp(-value));
}

double iou(const QRectF &a, const QRectF &b)
{
    const QRectF intersection = a.intersected(b);
    if (intersection.isEmpty())
        return 0.0;
    const double intersectionArea = intersection.width() * intersection.height();
    const double unionArea = a.width() * a.height() + b.width() * b.height() - intersectionArea;
    return unionArea > 0.0 ? intersectionArea / unionArea : 0.0;
}

/// Une cajas de la misma línea que el modelo haya podido partir en palabras.
/// No une cajas de alturas muy distintas (un título con una línea pequeña) ni
/// columnas separadas, para no mezclar dos bocadillos en una sola transcripción.
void mergeLineBoxes(QVector<QRectF> &boxes, QVector<double> *angles)
{
    bool merged = true;
    while (merged) {
        merged = false;
        for (int i = 0; i < boxes.size() && !merged; ++i) {
            for (int j = i + 1; j < boxes.size(); ++j) {
                QRectF a = boxes.at(i);
                QRectF b = boxes.at(j);
                // Dos columnas verticales vecinas no son una línea: se unirían
                // por su gran solape en Y y se leerían mezcladas.
                if (a.height() > a.width() * 1.2 && b.height() > b.width() * 1.2)
                    continue;
                const double minHeight = std::min(a.height(), b.height());
                const double maxHeight = std::max(a.height(), b.height());
                if (minHeight <= 0.0 || minHeight / maxHeight < 0.6)
                    continue;
                const double verticalOverlap = std::min(a.bottom(), b.bottom()) - std::max(a.top(), b.top());
                if (verticalOverlap / minHeight < 0.7)
                    continue;
                // La caja del modelo es más corta que la letra, así que el
                // hueco de palabra equivale a algo más de una altura de caja.
                // El margen entre bocadillos es mayor: 1.9 une la línea sin
                // fundir columnas distintas.
                const double gap = std::max(b.left() - a.right(), a.left() - b.right());
                if (gap > minHeight * kWordGapFactor)
                    continue;
                // La inclinación de la caja fusionada es la de su trozo mayor:
                // el pequeño suele ser una letra y su orientación no vale.
                if (angles) {
                    const double areaA = a.width() * a.height();
                    const double areaB = b.width() * b.height();
                    if (areaB > areaA)
                        (*angles)[i] = angles->value(j, 0.0);
                    angles->remove(j);
                }
                boxes[i] = a.united(b);
                boxes.remove(j);
                merged = true;
                break;
            }
        }
    }
}

/// Une en una sola fila los glifos de una columna ya girada. Las kana tienen
/// alturas distintas, así que se tolera más desfase en Y que en una línea
/// latina. Dos columnas distintas quedan en filas separadas: no se solapan en
/// Y y no se funden.
void mergeRotatedRows(QVector<QRectF> &boxes)
{
    bool merged = true;
    while (merged) {
        merged = false;
        for (int i = 0; i < boxes.size() && !merged; ++i) {
            for (int j = i + 1; j < boxes.size(); ++j) {
                const QRectF a = boxes.at(i);
                const QRectF b = boxes.at(j);
                const double minHeight = std::min(a.height(), b.height());
                if (minHeight <= 0.0)
                    continue;
                const double overlap =
                    std::min(a.bottom(), b.bottom()) - std::max(a.top(), b.top());
                if (overlap / minHeight < 0.4)
                    continue;
                const double gap = std::max(b.left() - a.right(), a.left() - b.right());
                const double maxHeight = std::max(a.height(), b.height());
                if (gap > maxHeight * 1.2)
                    continue;
                boxes[i] = a.united(b);
                boxes.remove(j);
                merged = true;
                break;
            }
        }
    }
}

} // namespace

void DetEngine::setPaths(const QString &runtimeDll, const QString &modelPath)
{
    m_runtimePath = runtimeDll;
    m_modelPath = modelPath;
}

bool DetEngine::ensureLoaded(QString *error)
{
    if (m_session.isLoaded())
        return true;
    if (!m_error.isEmpty()) {
        if (error)
            *error = m_error;
        return false;
    }

    const QString runtime = m_runtimePath.isEmpty() ? defaultRuntimePath() : m_runtimePath;
    const QString model = m_modelPath.isEmpty() ? defaultModelPath() : m_modelPath;

    if (!QFile::exists(model)) {
        m_error = QObject::tr("No se encuentra el modelo de detección en %1.\n"
                              "Ejecuta: py -3 tools/fetch_ocr_deps.py")
                      .arg(QDir::toNativeSeparators(model));
        if (error)
            *error = m_error;
        return false;
    }

    // El detector ve baldosas grandes: cuatro hilos casi duplican el ritmo
    // frente a dos, medido en esta máquina.
    if (!m_session.load(runtime, model, &m_error, 6)) {
        if (error)
            *error = m_error;
        return false;
    }
    return true;
}

QVector<QRectF> DetEngine::detectTile(OnnxRunner &session, const QImage &tile, int targetSide,
                                    QVector<double> *angles, double threshold)
{
    QVector<QRectF> boxes;
    if (angles)
        angles->clear();
    if (tile.isNull() || tile.width() < 16 || tile.height() < 16)
        return boxes;

    // No se reduce una baldosa ya acotada; solo se amplía si el recorte es
    // pequeño, para que el texto diminuto tenga altura suficiente en el mapa.
    double ratio = static_cast<double>(targetSide) / std::max(tile.width(), tile.height());
    ratio = std::clamp(ratio, 1.0, 2.5);
    int resizedWidth = std::max(kSizeMultiple,
                                static_cast<int>(std::round(tile.width() * ratio / kSizeMultiple)) * kSizeMultiple);
    int resizedHeight = std::max(kSizeMultiple,
                                 static_cast<int>(std::round(tile.height() * ratio / kSizeMultiple)) * kSizeMultiple);

    const QImage scaled = tile.scaled(resizedWidth, resizedHeight, Qt::IgnoreAspectRatio,
                                      Qt::SmoothTransformation)
                              .convertToFormat(QImage::Format_RGB888);

    const int width = scaled.width();
    const int height = scaled.height();
    std::vector<float> input(static_cast<size_t>(3) * width * height);
    const size_t plane = static_cast<size_t>(width) * height;
    const float means[3] = {0.485f, 0.456f, 0.406f}; // orden BGR, como en PaddleOCR
    const float stds[3] = {0.229f, 0.224f, 0.225f};

    for (int y = 0; y < height; ++y) {
        const uchar *row = scaled.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            const uchar *pixel = row + x * 3; // R, G, B
            const float values[3] = {pixel[2] / 255.0f, pixel[1] / 255.0f, pixel[0] / 255.0f};
            const size_t index = static_cast<size_t>(y) * width + x;
            for (int channel = 0; channel < 3; ++channel)
                input[channel * plane + index] = (values[channel] - means[channel]) / stds[channel];
        }
    }

    const std::vector<int64_t> shape = {1, 3, height, width};
    std::vector<float> output;
    std::vector<int64_t> outputShape;
    QString error;
    if (!session.run(input, shape, &output, &outputShape, &error))
        return boxes;

    if (outputShape.size() < 4)
        return boxes;
    const int mapHeight = static_cast<int>(outputShape[outputShape.size() - 2]);
    const int mapWidth = static_cast<int>(outputShape[outputShape.size() - 1]);
    if (mapWidth <= 0 || mapHeight <= 0 || output.size() < static_cast<size_t>(mapWidth) * mapHeight)
        return boxes;

    // Algunas exportaciones devuelven logits; se normaliza a probabilidad. El
    // mapa de este modelo ya viene en [0,1] con algún valor que se pasa de 1
    // por redondeo: si se le aplica la sigmoide, el fondo (0) sube a 0.5 y todo
    // el mapa queda como texto, una sola mancha del tamaño de la página que se
    // come las líneas. Por eso la sigmoide solo entra con valores claramente
    // fuera de rango.
    float maximum = 0.0f;
    float lowest = 1e9f;
    for (const float value : output) {
        maximum = std::max(maximum, value);
        lowest = std::min(lowest, value);
    }
    const bool needsSigmoid = maximum > 1.05f || lowest < -0.05f;

    std::vector<uchar> binary(static_cast<size_t>(mapWidth) * mapHeight, 0);
    for (int i = 0; i < mapWidth * mapHeight; ++i) {
        const float value = needsSigmoid ? sigmoid(output[static_cast<size_t>(i)]) : output[static_cast<size_t>(i)];
        binary[static_cast<size_t>(i)] = value >= threshold ? 1 : 0;
    }

    const double scaleX = static_cast<double>(tile.width()) / mapWidth;
    const double scaleY = static_cast<double>(tile.height()) / mapHeight;

    // Componentes conexas (8 vecinos) mediante pila explícita.
    std::vector<uchar> visited(binary.size(), 0);
    std::vector<int> stack;
    for (int startY = 0; startY < mapHeight; ++startY) {
        for (int startX = 0; startX < mapWidth; ++startX) {
            const size_t startIndex = static_cast<size_t>(startY) * mapWidth + startX;
            if (!binary[startIndex] || visited[startIndex])
                continue;

            int minX = startX;
            int maxX = startX;
            int minY = startY;
            int maxY = startY;
            int pixels = 0;
            // Momentos de la mancha: dan la dirección de la línea de texto.
            double sumX = 0.0;
            double sumY = 0.0;
            double sumXX = 0.0;
            double sumYY = 0.0;
            double sumXY = 0.0;

            stack.clear();
            stack.push_back(startY * mapWidth + startX);
            visited[startIndex] = 1;
            while (!stack.empty()) {
                const int current = stack.back();
                stack.pop_back();
                const int currentX = current % mapWidth;
                const int currentY = current / mapWidth;
                ++pixels;
                sumX += currentX;
                sumY += currentY;
                sumXX += static_cast<double>(currentX) * currentX;
                sumYY += static_cast<double>(currentY) * currentY;
                sumXY += static_cast<double>(currentX) * currentY;
                minX = std::min(minX, currentX);
                maxX = std::max(maxX, currentX);
                minY = std::min(minY, currentY);
                maxY = std::max(maxY, currentY);

                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dy == 0)
                            continue;
                        const int nx = currentX + dx;
                        const int ny = currentY + dy;
                        if (nx < 0 || ny < 0 || nx >= mapWidth || ny >= mapHeight)
                            continue;
                        const size_t neighbour = static_cast<size_t>(ny) * mapWidth + nx;
                        if (!binary[neighbour] || visited[neighbour])
                            continue;
                        visited[neighbour] = 1;
                        stack.push_back(ny * mapWidth + nx);
                    }
                }
            }

            const int boxWidth = maxX - minX + 1;
            const int boxHeight = maxY - minY + 1;
            if (pixels < 10 || boxWidth < 2 || boxHeight < 2)
                continue;

            QRectF box(minX * scaleX, minY * scaleY, boxWidth * scaleX, boxHeight * scaleY);
            // El mapa de este modelo adelgaza la línea: un renglón de 13 px
            // sale como una banda de 5 o 6 px. Una banda fina y larga es texto;
            // fina y corta, ruido del dibujo.
            if (box.height() < 5.0 || box.width() < 7.0)
                continue;
            if (box.height() < 7.0 && box.width() < 24.0)
                continue;

            // Ángulo de la mancha. En una línea ladeada la mancha del mapa es
            // una banda inclinada, y sus momentos dan la inclinación sin mirar
            // el dibujo que la rodea. Las manchas redondas o cortas no tienen
            // dirección fiable: quedan a 0°.
            double angle = 0.0;
            if (pixels >= 40) {
                const double meanX = sumX / pixels;
                const double meanY = sumY / pixels;
                const double varX = sumXX / pixels - meanX * meanX;
                const double varY = sumYY / pixels - meanY * meanY;
                const double covXY = sumXY / pixels - meanX * meanY;
                const double half = (varX - varY) / 2.0;
                const double root = std::sqrt(half * half + covXY * covXY);
                const double major = (varX + varY) / 2.0 + root;
                const double minor = (varX + varY) / 2.0 - root;
                if (minor > 0.5 && major / minor >= 3.0) {
                    angle = 0.5 * std::atan2(2.0 * covXY, varX - varY) * 180.0 / M_PI;
                    if (angle > 45.0)
                        angle -= 90.0;
                    else if (angle < -45.0)
                        angle += 90.0;
                }
            }
            // Sin relleno: la fusión de líneas compara cajas ajustadas y el
            // margen para el reconocimiento se añade al final, ya fusionadas.
            boxes.append(box);
            if (angles)
                angles->append(angle);
        }
    }

    return boxes;
}

bool DetEngine::ensurePool(int count)
{
    std::lock_guard<std::mutex> lock(m_poolMutex);
    if (static_cast<int>(m_pool.size()) >= count)
        return true;

    const QString runtime = m_runtimePath.isEmpty() ? defaultRuntimePath() : m_runtimePath;
    const QString model = m_modelPath.isEmpty() ? defaultModelPath() : m_modelPath;
    while (static_cast<int>(m_pool.size()) < count) {
        auto runner = std::make_unique<OnnxRunner>();
        QString error;
        if (!runner->load(runtime, model, &error, 6)) {
            // Sin sesiones extra se trabaja en serie: es más lento, no un error.
            m_pool.clear();
            return false;
        }
        m_pool.push_back(std::move(runner));
    }
    return true;
}

QVector<QRectF> DetEngine::detectTiles(const QImage &image, int targetSide, QVector<double> *angles,
                                      double threshold)
{
    // Sin umbral explícito se usa el del detector. Con uno mayor se separan
    // las líneas de un globo que el mapa funde en una sola mancha.
    if (threshold <= 0.0)
        threshold = kThreshold;
    QVector<QRectF> boxes;
    if (angles)
        angles->clear();
    const int tileWidth = std::min(image.width(), kTileMaxSide);
    const int tileHeight = std::min(image.height(), kTileMaxSide);
    const int stepX = std::max(1, static_cast<int>(tileWidth * (1.0 - kTileOverlap)));
    const int stepY = std::max(1, static_cast<int>(tileHeight * (1.0 - kTileOverlap)));

    QVector<QRect> regions;
    for (int y = 0; y < image.height(); y += stepY) {
        for (int x = 0; x < image.width(); x += stepX) {
            const QRect region(x, y, std::min(tileWidth, image.width() - x),
                               std::min(tileHeight, image.height() - y));
            if (region.width() < 32 || region.height() < 16)
                continue;
            regions.append(region);
            if (x + tileWidth >= image.width())
                break;
        }
        if (y + tileHeight >= image.height())
            break;
    }
    if (regions.isEmpty())
        return boxes;

    struct TileOutput {
        QVector<QRectF> boxes;
        QVector<double> angles;
    };
    QVector<TileOutput> outputs(regions.size());

    // Una página normal cabe en una sola baldosa; el reparto por hilos ayuda
    // en páginas grandes o con la pasada fina, que sí tiene varias baldosas.
    const int workers = std::clamp(QThread::idealThreadCount(), 1, 3);
    if (regions.size() >= 2 && workers > 1 && ensurePool(workers)) {
        const QImage source = image;
        std::vector<std::thread> threads;
        threads.reserve(workers);
        for (int worker = 0; worker < workers; ++worker) {
            threads.emplace_back([this, &source, &regions, &outputs, worker, workers,
                                  targetSide, threshold]() {
                OnnxRunner &session = *m_pool[static_cast<size_t>(worker)];
                for (int index = worker; index < regions.size(); index += workers) {
                    QVector<double> localAngles;
                    outputs[index].boxes = detectTile(session, source.copy(regions.at(index)),
                                                      targetSide, &localAngles, threshold);
                    outputs[index].angles = localAngles;
                }
            });
        }
        for (std::thread &thread : threads)
            thread.join();
    } else {
        for (int index = 0; index < regions.size(); ++index) {
            QVector<double> localAngles;
            outputs[index].boxes = detectTile(m_session, image.copy(regions.at(index)), targetSide,
                                              &localAngles, threshold);
            outputs[index].angles = localAngles;
        }
    }

    for (int index = 0; index < regions.size(); ++index) {
        const QRect &region = regions.at(index);
        const TileOutput &output = outputs.at(index);
        for (int i = 0; i < output.boxes.size(); ++i) {
            QRectF box = output.boxes.at(i);
            box.translate(region.topLeft());
            boxes.append(box);
            if (angles)
                angles->append(output.angles.value(i, 0.0));
        }
    }
    return boxes;
}

QVector<QRectF> DetEngine::detectPlain(const QImage &image, double scale,
                                      QVector<double> *angles)
{
    if (angles)
        angles->clear();
    if (image.isNull() || image.width() < 16 || image.height() < 16)
        return {};
    const int side = static_cast<int>(
        std::lround(std::max(image.width(), image.height()) * std::max(1.0, scale)));
    return detectTiles(image, side, angles);
}

QVector<QRectF> DetEngine::detectOverview(const QImage &image, QVector<double> *angles)
{
    if (angles)
        angles->clear();
    const int maxSide = std::max(image.width(), image.height());
    if (maxSide <= kOverviewTargetSide)
        return detectFull(image, angles);
    const double scale = static_cast<double>(kOverviewTargetSide) / maxSide;
    const int scaledWidth = std::max(8, static_cast<int>(std::lround(image.width() * scale)));
    const int scaledHeight = std::max(8, static_cast<int>(std::lround(image.height() * scale)));
    const QImage small = image.scaled(scaledWidth, scaledHeight, Qt::IgnoreAspectRatio,
                                      Qt::SmoothTransformation);
    if (small.isNull())
        return {};
    QVector<double> smallAngles;
    const QVector<QRectF> boxes = detectFull(small, &smallAngles);
    const double scaleX = static_cast<double>(image.width()) / small.width();
    const double scaleY = static_cast<double>(image.height()) / small.height();
    const QRectF bounds(0, 0, image.width(), image.height());
    QVector<QRectF> mapped;
    for (int index = 0; index < boxes.size(); ++index) {
        const QRectF &box = boxes.at(index);
        const QRectF scaled(box.x() * scaleX, box.y() * scaleY, box.width() * scaleX,
                            box.height() * scaleY);
        const QRectF clipped = scaled.intersected(bounds);
        if (clipped.width() < 7.0 || clipped.height() < 5.0)
            continue;
        mapped.append(clipped);
        if (angles)
            angles->append(smallAngles.value(index, 0.0));
    }
    if (qEnvironmentVariableIsSet("ET_OCR_STATS"))
        fprintf(stdout, "OVERVIEW %dx%d -> %dx%d cajas=%d\n", image.width(), image.height(),
                small.width(), small.height(), static_cast<int>(mapped.size()));
    return mapped;
}

QVector<QRectF> DetEngine::refineOverviewRegions(const QImage &image,
                                                   const QVector<QRectF> &regions,
                                                   const QVector<double> &regionAngles,
                                                   QVector<double> *angles)
{
    if (angles)
        angles->clear();
    const QRectF imageBounds(image.rect());
    // Las cajas que se pisan (por ejemplo, "THE" y "MOON" en un rótulo de
    // dos líneas) se unen en una sola ventana para que el detector fino lea
    // el conjunto como lo haría en la página completa, sin cortar letras.
    struct Group {
        QRectF rect;
        double angle = 0.0;
        double area = 0.0;
    };
    QVector<Group> groups;
    for (int index = 0; index < regions.size(); ++index) {
        const QRectF rect = regions.at(index).normalized().intersected(imageBounds);
        if (rect.width() < 4.0 || rect.height() < 4.0)
            continue;
        const double angle = regionAngles.value(index, 0.0);
        const double area = rect.width() * rect.height();
        bool merged = false;
        for (Group &group : groups) {
            if (!group.rect.intersects(rect))
                continue;
            if (area > group.area) {
                group.angle = angle;
                group.area = area;
            }
            group.rect = group.rect.united(rect);
            merged = true;
            break;
        }
        if (!merged)
            groups.append({rect, angle, area});
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (int i = 0; i < groups.size() && !changed; ++i) {
            for (int j = i + 1; j < groups.size(); ++j) {
                if (!groups.at(i).rect.intersects(groups.at(j).rect))
                    continue;
                if (groups.at(j).area > groups.at(i).area) {
                    groups[i].angle = groups.at(j).angle;
                    groups[i].area = groups.at(j).area;
                }
                groups[i].rect = groups.at(i).rect.united(groups.at(j).rect);
                groups.remove(j);
                changed = true;
                break;
            }
        }
    }

    QVector<QRectF> result;
    QVector<double> resultAngles;
    for (const Group &group : groups) {
        const QRectF region = group.rect.intersected(imageBounds);
        if (region.width() < 4.0 || region.height() < 4.0)
            continue;
        // Margen para recuperar la línea que la vista general cortó o que
        // quedó pegada debajo (una nota pequeña). En una caja ancha y baja el
        // detector es más fino que la letra y hace falta más margen vertical.
        const double padX = std::clamp(region.width() * 0.22, 6.0, 260.0);
        const double verticalFactor = region.width() > region.height() * 2.0 ? 1.0 : 0.45;
        const double padY = std::clamp(region.height() * verticalFactor, 6.0, 240.0);
        const QRect area = region.adjusted(-padX, -padY, padX, padY)
                               .toAlignedRect()
                               .intersected(image.rect());
        if (area.width() < 16 || area.height() < 16)
            continue;
        // Sin ampliar: la vista general ya demostró que el texto es lo bastante
        // grande. Si el área pasa de una baldosa, se reduce hasta que quepa
        // entera: partirla en dos baldosas cortaba los rótulos grandes por la
        // mitad ("I'M FLYING!?" perdía el final).
        QImage crop = image.copy(area);
        double factor = 1.0;
        const int cropSide = std::max(crop.width(), crop.height());
        if (cropSide > kTileMaxSide) {
            factor = static_cast<double>(kTileMaxSide) / cropSide;
            crop = crop.scaled(std::max(8, int(std::lround(crop.width() * factor))),
                               std::max(8, int(std::lround(crop.height() * factor))),
                               Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
        const int targetSide =
            std::min(std::max(crop.width(), crop.height()), kTileMaxSide);
        QVector<double> localAngles;
        const QVector<QRectF> local =
            detectTiles(crop, targetSide, &localAngles);
        if (local.isEmpty()) {
            bool duplicate = false;
            for (const QRectF &existing : result) {
                if (iou(existing, region) > 0.5) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) {
                result.append(region);
                resultAngles.append(group.angle);
            }
            continue;
        }
        struct LocalBox {
            QRectF rect;
            double angle = 0.0;
        };
        QVector<LocalBox> localBoxes;
        for (int line = 0; line < local.size(); ++line) {
            QRectF box = local.at(line);
            if (factor != 1.0)
                box = QRectF(box.x() / factor, box.y() / factor,
                             box.width() / factor, box.height() / factor);
            box.translate(area.topLeft());
            box = box.intersected(imageBounds);
            if (box.width() < 7.0 || box.height() < 5.0)
                continue;
            localBoxes.append({box, localAngles.value(line, 0.0)});
        }
        // Rótulo con relleno blanco y contorno grueso: el detector normal lo
        // parte en letras sueltas o lo pierde ("HELP!" salía como "E"). Se
        // repite la detección sobre la máscara de tinta clara interior, que
        // deja las letras limpias sobre blanco. Solo si la detección normal
        // cubre poco de la región, para no gastar una pasada en texto normal.
        double largestArea = 0.0;
        for (const LocalBox &box : localBoxes)
            largestArea = std::max(largestArea, box.rect.width() * box.rect.height());
        if (localBoxes.isEmpty() || largestArea < region.width() * region.height() * 0.35) {
            QImage maskSource = image.copy(area);
            double maskFactor = 1.0;
            const int fullSide = std::max(maskSource.width(), maskSource.height());
            if (fullSide > kTileMaxSide) {
                maskFactor = static_cast<double>(kTileMaxSide) / fullSide;
                maskSource = maskSource.scaled(
                    std::max(8, int(std::lround(maskSource.width() * maskFactor))),
                    std::max(8, int(std::lround(maskSource.height() * maskFactor))),
                    Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            }
            const QImage mask = et::detail::lightFillBinary(maskSource);
            if (!mask.isNull()) {
                QVector<double> maskAngles;
                const QVector<QRectF> found = detectFull(mask, &maskAngles);
                for (int index = 0; index < found.size(); ++index) {
                    const QRect maskRect = found.at(index).toAlignedRect().intersected(mask.rect());
                    if (maskRect.width() < 12 || maskRect.height() < 8)
                        continue;
                    // Un globo blanco entero se vuelve una mancha negra maciza:
                    // no es texto. Las letras ocupan una parte pequeña de su caja.
                    qint64 ink = 0;
                    for (int y = maskRect.top(); y <= maskRect.bottom(); ++y) {
                        const uchar *row = mask.constScanLine(y);
                        for (int x = maskRect.left(); x <= maskRect.right(); ++x)
                            ink += row[x] < 128 ? 1 : 0;
                    }
                    const double density = double(ink) / (maskRect.width() * maskRect.height());
                    if (density > 0.65)
                        continue;
                    QRectF box = found.at(index);
                    if (maskFactor != 1.0)
                        box = QRectF(box.x() / maskFactor, box.y() / maskFactor,
                                     box.width() / maskFactor, box.height() / maskFactor);
                    box.translate(area.topLeft());
                    box = box.intersected(imageBounds);
                    if (box.width() < 20.0 || box.height() < 10.0)
                        continue;
                    localBoxes.append({box, maskAngles.value(index, 0.0)});
                }
            }
        }
        // El detector a veces parte una línea por un signo ("patreon.com" y
        // "MrMelted"): se vuelven a unir las cajas de la misma línea.
        for (bool merged = true; merged;) {
            merged = false;
            for (int i = 0; i < localBoxes.size() && !merged; ++i) {
                for (int j = i + 1; j < localBoxes.size(); ++j) {
                    const QRectF a = localBoxes.at(i).rect;
                    const QRectF b = localBoxes.at(j).rect;
                    const double minHeight = std::min(a.height(), b.height());
                    const double maxHeight = std::max(a.height(), b.height());
                    if (minHeight <= 0.0 || minHeight / maxHeight < 0.5)
                        continue;
                    if (std::abs(a.center().y() - b.center().y()) > minHeight * 0.45)
                        continue;
                    const double gap = std::max(b.left() - a.right(), a.left() - b.right());
                    if (gap > maxHeight * 3.0)
                        continue;
                    if (b.width() * b.height() > a.width() * a.height())
                        localBoxes[i].angle = localBoxes.at(j).angle;
                    localBoxes[i].rect = a.united(b);
                    localBoxes.remove(j);
                    merged = true;
                    break;
                }
            }
        }
        for (int line = 0; line < localBoxes.size(); ++line) {
            const QRectF box = localBoxes.at(line).rect;
            const double localAngle = localBoxes.at(line).angle;
            bool duplicate = false;
            for (int existing = 0; existing < result.size(); ++existing) {
                if (iou(result.at(existing), box) > 0.5) {
                    const double oldArea =
                        result.at(existing).width() * result.at(existing).height();
                    if (box.width() * box.height() > oldArea) {
                        result[existing] = box;
                        resultAngles[existing] = localAngle;
                    }
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) {
                result.append(box);
                resultAngles.append(localAngle);
            }
        }
    }
    if (angles)
        *angles = resultAngles;
    if (qEnvironmentVariableIsSet("ET_OCR_STATS"))
        fprintf(stdout, "REFINADO grupos=%d regiones=%d cajas=%d\n",
                static_cast<int>(groups.size()), static_cast<int>(regions.size()),
                static_cast<int>(result.size()));
    return result;
}

QVector<QRectF> DetEngine::detect(const QImage &image, QVector<double> *angles)
{
    if (angles)
        angles->clear();
    if (image.isNull() || image.width() < 8 || image.height() < 8)
        return {};
    const qint64 pixels = static_cast<qint64>(image.width()) * image.height();
    if (pixels >= kOverviewMinPixels
        && std::max(image.width(), image.height()) > kOverviewTargetSide) {
        QVector<double> overviewAngles;
        const QVector<QRectF> overview = detectOverview(image, &overviewAngles);
        if (!overview.isEmpty()) {
            QVector<double> refinedAngles;
            const QVector<QRectF> refined =
                refineOverviewRegions(image, overview, overviewAngles, &refinedAngles);
            if (!refined.isEmpty()) {
                if (angles)
                    *angles = refinedAngles;
                return refined;
            }
            if (angles)
                *angles = overviewAngles;
            return overview;
        }
        // Si la vista general no encuentra nada, se conserva la pasada
        // completa para no dejar sin texto una página de letra diminuta.
        if (angles)
            angles->clear();
    }
    return detectFull(image, angles);
}

QVector<QRectF> DetEngine::detectFull(const QImage &image, QVector<double> *angles)
{
    QVector<QRectF> boxes;
    QVector<double> boxAngles;
    if (angles)
        angles->clear();
    if (image.isNull() || image.width() < 8 || image.height() < 8)
        return boxes;

    boxes = detectTiles(image, kTileTargetSide, &boxAngles);

    // Un globo con renglones juntos puede salir como una sola mancha casi del
    // tamaño de la página. Esa caja se come todas las líneas de dentro, así
    // que la zona se vuelve a detectar con un umbral más alto, que separa el
    // texto del fondo. Sin esto se leía una línea por globo y las demás se
    // perdían (medido con las páginas de prueba).
    // También se intenta partir bloques altos que parecen varios párrafos/líneas
    // unidos; solo se acepta la partición si produce 2 o más cajas.
    {
        QVector<QRectF> separated;
        QVector<double> separatedAngles;
        bool foundBlob = false;
        for (int index = 0; index < boxes.size(); ++index) {
            const QRectF &box = boxes.at(index);
            const double area = box.width() * box.height();
            const double pageArea = static_cast<double>(image.width()) * image.height();
            const bool hugeBlob = box.height() > image.height() * 0.3 || area > pageArea * 0.4;
            // Bloque que puede contener varias líneas fusionadas (incluye párrafos
            // anchos). Solo se acepta el corte si produce 2+ cajas apiladas.
            const bool tallBlock = !hugeBlob
                                   && box.height() > 55.0
                                   && box.width() > 40.0;
            if (!hugeBlob && !tallBlock) {
                separated.append(box);
                separatedAngles.append(boxAngles.value(index, 0.0));
                continue;
            }
            const QRect region = box.toAlignedRect().intersected(image.rect());
            if (region.width() < 32 || region.height() < 16) {
                separated.append(box);
                separatedAngles.append(boxAngles.value(index, 0.0));
                continue;
            }
            const QImage crop = image.copy(region);
            QVector<QRectF> inner;
            QVector<double> innerAngles;
            const int side = std::max(crop.width(), crop.height());
            for (const double threshold : {0.45, 0.6, 0.75}) {
                inner = detectTiles(crop, side, &innerAngles, threshold);
                if (inner.size() >= 2)
                    break;
            }
            bool acceptSplit = inner.size() >= 2;
            if (acceptSplit && !hugeBlob) {
                // Evita partir una sola línea grande en trozos horizontales.
                double minCy = 1e9;
                double maxCy = -1e9;
                QVector<double> innerHeights;
                innerHeights.reserve(inner.size());
                for (const QRectF &r : inner) {
                    minCy = std::min(minCy, r.center().y());
                    maxCy = std::max(maxCy, r.center().y());
                    innerHeights.append(r.height());
                }
                std::sort(innerHeights.begin(), innerHeights.end());
                const double medH = innerHeights.at(innerHeights.size() / 2);
                // Acepta solo si hay separación vertical real (varias líneas).
                acceptSplit = (maxCy - minCy) > std::max(8.0, medH * 0.8)
                              && box.height() > medH * 1.6;
            }
            if (acceptSplit) {
                foundBlob = true;
                for (int i = 0; i < inner.size(); ++i) {
                    QRectF line = inner.at(i);
                    line.translate(region.topLeft());
                    separated.append(line);
                    separatedAngles.append(innerAngles.value(i, 0.0));
                }
            } else {
                // No se pudo partir: conservar la caja original.
                separated.append(box);
                separatedAngles.append(boxAngles.value(index, 0.0));
            }
        }
        if (foundBlob) {
            boxes = separated;
            boxAngles = separatedAngles;
        }
    }

    // Texto diminuto o pixelado: el modelo DB necesita unos 20 px de altura de
    // letra. Sus cajas son más bajas que las letras, así que una mediana de
    // 12 px delata texto que se queda al límite. En ese caso se repite la
    // detección con más resolución y se unen las dos pasadas: la segunda
    // encuentra líneas que la primera no vio ("Hmm?" de 20 px).
    if (!boxes.isEmpty()) {
        QVector<double> heights;
        heights.reserve(boxes.size());
        for (const QRectF &box : boxes)
            heights.append(box.height());
        std::sort(heights.begin(), heights.end());
        const double median = heights.at(heights.size() / 2);
        if (median < 12.0) {
            QVector<double> detailAngles;
            const QVector<QRectF> detailed = detectTiles(image, kDetailTargetSide, &detailAngles);
            // La pasada fina solo rellena huecos: si su caja pisa una ya
            // conocida, se descarta. Al revés, una caja grande de la pasada
            // fina se comía dos líneas buenas y las fundía en un bloque que
            // luego se leía mal.
            for (int index = 0; index < detailed.size(); ++index) {
                const QRectF &candidate = detailed.at(index);
                bool overlaps = false;
                for (const QRectF &existing : boxes) {
                    if (iou(existing, candidate) > 0.2) {
                        overlaps = true;
                        break;
                    }
                }
                // Un trozo menor que una letra no es una línea de texto: la
                // pasada fina lo saca del dibujo.
                if (overlaps || candidate.width() < 30.0 || candidate.height() < 5.0)
                    continue;
                boxes.append(candidate);
                boxAngles.append(detailAngles.value(index, 0.0));
            }
        }
    }

    // Elimina duplicados del solape entre baldosas. Cuando dos cajas se
    // solapan se conserva la unión, no la primera: una línea que cruza el
    // borde de una baldosa aparece truncada en una y completa en la vecina, y
    // quedarse con la truncada perdía el final de la línea.

    QVector<QRectF> unique;
    QVector<double> uniqueAngles;
    for (int index = 0; index < boxes.size(); ++index) {
        const QRectF box = boxes.at(index);
        bool duplicate = false;
        for (int j = 0; j < unique.size(); ++j) {
            if (iou(unique.at(j), box) > 0.6) {
                const double existingArea = unique.at(j).width() * unique.at(j).height();
                const double candidateAngle = boxAngles.value(index, 0.0);
                // Un ángulo medido vale más que un 0 por defecto: si una de las
                // cajas veía la inclinación, la unión la conserva.
                if (candidateAngle != 0.0 && uniqueAngles.at(j) == 0.0)
                    uniqueAngles[j] = candidateAngle;
                else if (box.width() * box.height() > existingArea)
                    uniqueAngles[j] = candidateAngle;
                unique[j] = unique.at(j).united(box);
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            unique.append(box);
            uniqueAngles.append(boxAngles.value(index, 0.0));
        }
    }

    mergeLineBoxes(unique, &uniqueAngles);

    // Margen mínimo de seguridad: el recorte definitivo se ajusta a las filas
    // con tinta antes de reconocer (ver OnnxOcrPlugin::textCrop).
    const QRectF imageRect(0, 0, image.width(), image.height());
    QVector<QRectF> padded;
    QVector<double> paddedAngles;
    for (int index = 0; index < unique.size(); ++index) {
        QRectF box = unique.at(index);
        const double padY = std::max(1.0, box.height() * kLinePadY);
        const double padX = std::max(1.0, box.width() * kLinePadX);
        box.adjust(-padX, -padY, padX, padY);
        box = box.intersected(imageRect);
        if (box.width() < 7.0 || box.height() < 5.0)
            continue;
        padded.append(box);
        paddedAngles.append(uniqueAngles.value(index, 0.0));
    }

    QVector<int> order(padded.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&padded](int a, int b) {
        // Orden aproximado de lectura horizontal; el vertical lo reordena el
        // documento al conocer qué bloques son columnas.
        const QRectF &first = padded.at(a);
        const QRectF &second = padded.at(b);
        if (std::abs(first.top() - second.top())
            > std::min(first.height(), second.height()) * 0.6)
            return first.top() < second.top();
        return first.left() < second.left();
    });
    boxes.clear();
    for (const int index : order) {
        boxes.append(padded.at(index));
        if (angles)
            angles->append(paddedAngles.value(index, 0.0));
    }
    return boxes;
}

QVector<QRectF> DetEngine::detectRotated(const QImage &image)
{
    QVector<QRectF> result;
    if (image.isNull() || image.width() < 16 || image.height() < 16)
        return result;

    const qint64 pixels = static_cast<qint64>(image.width()) * image.height();
    if (pixels >= kOverviewMinPixels
        && std::max(image.width(), image.height()) > kOverviewTargetSide) {
        // En una página enorme la pasada girada también va sobre la vista
        // general: girar y recorrer 52 MP completos duplicaría el coste.
        const double scale =
            static_cast<double>(kOverviewTargetSide) / std::max(image.width(), image.height());
        const int scaledWidth = std::max(16, static_cast<int>(std::lround(image.width() * scale)));
        const int scaledHeight = std::max(16, static_cast<int>(std::lround(image.height() * scale)));
        const QImage small = image.scaled(scaledWidth, scaledHeight, Qt::IgnoreAspectRatio,
                                          Qt::SmoothTransformation);
        if (small.isNull())
            return result;
        const QImage turned = small.transformed(QTransform().rotate(-90), Qt::SmoothTransformation);
        QVector<QRectF> rows = detectFull(turned, nullptr);
        mergeRotatedRows(rows);
        const double scaleX = static_cast<double>(image.width()) / small.width();
        const double scaleY = static_cast<double>(image.height()) / small.height();
        const double smallWidth = small.width();
        const QRectF bounds(image.rect());
        for (const QRectF &box : rows) {
            const QRectF inSmall(smallWidth - box.bottom() - 1.0, box.left(), box.height(),
                                 box.width());
            const QRectF mapped(inSmall.x() * scaleX, inSmall.y() * scaleY,
                                inSmall.width() * scaleX, inSmall.height() * scaleY);
            const QRectF clipped = mapped.intersected(bounds);
            if (clipped.width() < 7.0 || clipped.height() < 7.0)
                continue;
            result.append(clipped);
        }
        return result;
    }

    // 90° en sentido antihorario: el texto vertical se convierte en líneas
    // horizontales, que es lo que el modelo detecta bien.
    const QImage turned = image.transformed(QTransform().rotate(-90), Qt::SmoothTransformation);
    QVector<QRectF> rows = detect(turned);
    mergeRotatedRows(rows);
    const double width = image.width();
    for (const QRectF &box : rows) {
        // Deshace el giro: el borde derecho girado es el borde superior original.
        const QRectF mapped(width - box.bottom() - 1.0, box.left(), box.height(), box.width());
        const QRectF clipped = mapped.intersected(QRectF(image.rect()));
        if (clipped.width() < 7.0 || clipped.height() < 7.0)
            continue;
        result.append(clipped);
    }
    return result;
}

} // namespace et
