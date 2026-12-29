#include "RecEngine.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QObject>
#include <QTextStream>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace et {
namespace {

constexpr int kInputHeight = 48;
constexpr int kMinInputWidth = 16;
constexpr int kMaxInputWidth = 3200;

QString defaultRuntimePath()
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/onnxruntime.dll");
}

QString defaultModelPath()
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/models/rec.onnx");
}

QString defaultDictPath()
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/models/ppocr_keys_v1.txt");
}

/// Reescalado separable con filtro Lanczos de 3 lóbulos. Se usa solo como
/// reintento de columnas estrechas: el suavizado de Qt (bilineal) emborrona
/// los trazos y el modelo pierde los kana pequeños y las rayas.
struct LanczosTable {
    int taps = 0;
    std::vector<int> start;
    std::vector<float> weights;
};

double lanczosKernel(double x)
{
    constexpr double a = 3.0;
    if (x <= -a || x >= a)
        return 0.0;
    if (std::abs(x) < 1e-9)
        return 1.0;
    const double pix = M_PI * x;
    return a * std::sin(pix) * std::sin(pix / a) / (pix * pix);
}

LanczosTable buildLanczosTable(int sourceSize, int targetSize)
{
    constexpr int a = 3;
    const int taps = 2 * a;
    LanczosTable table;
    table.taps = taps;
    table.start.resize(static_cast<size_t>(targetSize));
    table.weights.resize(static_cast<size_t>(targetSize) * taps);
    const double scale = static_cast<double>(sourceSize) / targetSize;
    for (int i = 0; i < targetSize; ++i) {
        const double center = (i + 0.5) * scale - 0.5;
        const int left = static_cast<int>(std::floor(center)) - (a - 1);
        double sum = 0.0;
        for (int k = 0; k < taps; ++k) {
            const double w = lanczosKernel(center - (left + k));
            table.weights[static_cast<size_t>(i) * taps + k] = static_cast<float>(w);
            sum += w;
        }
        if (std::abs(sum) > 1e-9) {
            for (int k = 0; k < taps; ++k)
                table.weights[static_cast<size_t>(i) * taps + k] /= static_cast<float>(sum);
        }
        table.start[static_cast<size_t>(i)] = left;
    }
    return table;
}

QImage scaleLanczos(const QImage &source, int targetWidth, int targetHeight)
{
    const QImage in = source.convertToFormat(QImage::Format_RGB32);
    const int sourceWidth = in.width();
    const int sourceHeight = in.height();
    if (sourceWidth <= 0 || sourceHeight <= 0 || targetWidth <= 0 || targetHeight <= 0)
        return QImage();

    const LanczosTable horizontal = buildLanczosTable(sourceWidth, targetWidth);
    std::vector<float> middle(static_cast<size_t>(sourceHeight) * targetWidth * 3);
    for (int y = 0; y < sourceHeight; ++y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(in.constScanLine(y));
        float *dst = middle.data() + static_cast<size_t>(y) * targetWidth * 3;
        for (int x = 0; x < targetWidth; ++x) {
            const int left = horizontal.start[static_cast<size_t>(x)];
            const float *w = horizontal.weights.data()
                             + static_cast<size_t>(x) * horizontal.taps;
            float r = 0.0f;
            float g = 0.0f;
            float b = 0.0f;
            for (int k = 0; k < horizontal.taps; ++k) {
                int j = left + k;
                if (j < 0)
                    j = 0;
                else if (j >= sourceWidth)
                    j = sourceWidth - 1;
                const QRgb p = row[j];
                r += static_cast<float>(qRed(p)) * w[k];
                g += static_cast<float>(qGreen(p)) * w[k];
                b += static_cast<float>(qBlue(p)) * w[k];
            }
            dst[x * 3] = r;
            dst[x * 3 + 1] = g;
            dst[x * 3 + 2] = b;
        }
    }

    const LanczosTable vertical = buildLanczosTable(sourceHeight, targetHeight);
    QImage out(targetWidth, targetHeight, QImage::Format_RGB32);
    const auto clampByte = [](float value) {
        return static_cast<int>(std::clamp(value + 0.5f, 0.0f, 255.0f));
    };
    for (int y = 0; y < targetHeight; ++y) {
        QRgb *dst = reinterpret_cast<QRgb *>(out.scanLine(y));
        const int top = vertical.start[static_cast<size_t>(y)];
        const float *w = vertical.weights.data()
                         + static_cast<size_t>(y) * vertical.taps;
        for (int x = 0; x < targetWidth; ++x) {
            float r = 0.0f;
            float g = 0.0f;
            float b = 0.0f;
            for (int k = 0; k < vertical.taps; ++k) {
                int j = top + k;
                if (j < 0)
                    j = 0;
                else if (j >= sourceHeight)
                    j = sourceHeight - 1;
                const float *p = middle.data()
                                 + (static_cast<size_t>(j) * targetWidth + x) * 3;
                r += p[0] * w[k];
                g += p[1] * w[k];
                b += p[2] * w[k];
            }
            dst[x] = qRgb(clampByte(r), clampByte(g), clampByte(b));
        }
    }
    return out;
}

} // namespace

QImage lanczosResample(const QImage &source, int width, int height)
{
    return scaleLanczos(source, width, height);
}

void RecEngine::setPaths(const QString &runtimeDll, const QString &modelPath, const QString &dictPath)
{
    m_runtimePath = runtimeDll;
    m_modelPath = modelPath;
    m_dictPath = dictPath;
}

QString RecEngine::dictionarySizeLabel() const
{
    return QString::number(m_dictionary.size());
}

bool RecEngine::ensureLoaded(QString *error)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_session.isLoaded())
        return true;
    if (!m_error.isEmpty()) {
        if (error)
            *error = m_error;
        return false;
    }

    const QString runtime = m_runtimePath.isEmpty() ? defaultRuntimePath() : m_runtimePath;
    const QString model = m_modelPath.isEmpty() ? defaultModelPath() : m_modelPath;
    const QString dict = m_dictPath.isEmpty() ? defaultDictPath() : m_dictPath;

    auto fail = [this, error](const QString &message) {
        m_error = message;
        if (error)
            *error = message;
        return false;
    };

    if (!QFile::exists(model)) {
        return fail(QObject::tr("No se encuentra el modelo de reconocimiento en %1.\n"
                                "Ejecuta: py -3 tools/fetch_ocr_deps.py")
                        .arg(QDir::toNativeSeparators(model)));
    }

    QString sessionError;
    if (!m_session.load(runtime, model, &sessionError))
        return fail(sessionError);

    // Los modelos PP-OCRv5 traen su diccionario en los metadatos; el orden de la
    // lista publicada en PaddleOCR no siempre coincide con el de los pesos.
    const QString embedded = m_session.modelMetadata(QStringLiteral("character"));
    if (!embedded.isEmpty()) {
        const QStringList characters = embedded.split(QLatin1Char('\n'));
        for (const QString &character : characters) {
            if (character.isEmpty())
                continue;
            m_dictionary.append(character.left(1));
        }
    } else {
        if (!QFile::exists(dict)) {
            return fail(QObject::tr("No se encuentra el diccionario OCR en %1.\n"
                                    "Ejecuta: py -3 tools/fetch_ocr_deps.py")
                            .arg(QDir::toNativeSeparators(dict)));
        }

        QFile dictionaryFile(dict);
        if (!dictionaryFile.open(QIODevice::ReadOnly))
            return fail(QObject::tr("No se pudo leer el diccionario: %1").arg(dictionaryFile.errorString()));

        QTextStream stream(&dictionaryFile);
        stream.setEncoding(QStringConverter::Utf8);
        while (!stream.atEnd()) {
            QString line = stream.readLine();
            if (line.endsWith(QLatin1Char('\r')))
                line.chop(1);
            if (line.isEmpty())
                continue;
            m_dictionary.append(line.left(1));
        }
        dictionaryFile.close();
    }
    if (m_dictionary.isEmpty())
        return fail(QObject::tr("El diccionario OCR está vacío."));
    // PP-OCR entrena con un espacio adicional al final del diccionario.
    m_dictionary.append(QStringLiteral(" "));

    return true;
}

bool RecEngine::runModel(const QImage &lineCrop, int inputHeight, std::vector<float> *output,
                         std::vector<int64_t> *outputShape, QString *error, bool lanczos)
{
    QString loadError;
    if (!ensureLoaded(&loadError)) {
        if (error)
            *error = loadError;
        return false;
    }

    if (lineCrop.isNull() || lineCrop.width() < 4 || lineCrop.height() < 4) {
        if (error)
            *error = QObject::tr("El recorte de la línea es demasiado pequeño.");
        return false;
    }

    // PP-OCR se entrenó con texto oscuro sobre fondo claro: si el recorte es
    // mayoritariamente oscuro (un pie de foto, por ejemplo) se invierte.
    QImage working = lineCrop.convertToFormat(QImage::Format_RGB32);
    {
        quint64 luminanceSum = 0;
        for (int y = 0; y < working.height(); ++y) {
            const QRgb *row = reinterpret_cast<const QRgb *>(working.constScanLine(y));
            for (int x = 0; x < working.width(); ++x) {
                const QRgb pixel = row[x];
                luminanceSum += (qRed(pixel) * 299 + qGreen(pixel) * 587 + qBlue(pixel) * 114) / 1000;
            }
        }
        const double mean = static_cast<double>(luminanceSum)
                            / (static_cast<double>(working.width()) * working.height());
        if (mean < 110.0)
            working.invertPixels(QImage::InvertRgb);
    }

    inputHeight = std::clamp(inputHeight, 16, 160);
    QImage rgb = working.convertToFormat(QImage::Format_RGB888);
    int targetWidth = static_cast<int>(
        std::lround(static_cast<double>(rgb.width()) * inputHeight / std::max(1, rgb.height())));
    targetWidth = std::clamp(targetWidth, kMinInputWidth, kMaxInputWidth);
    if (rgb.height() != inputHeight || rgb.width() != targetWidth) {
        if (lanczos)
            rgb = scaleLanczos(rgb, targetWidth, inputHeight)
                      .convertToFormat(QImage::Format_RGB888);
        else
            rgb = rgb.scaled(targetWidth, inputHeight, Qt::IgnoreAspectRatio,
                             Qt::SmoothTransformation);
    }

    const int width = rgb.width();
    const int height = rgb.height();
    std::vector<float> input(static_cast<size_t>(3) * width * height);
    const size_t plane = static_cast<size_t>(width) * height;
    for (int y = 0; y < height; ++y) {
        const uchar *row = rgb.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            const uchar *pixel = row + x * 3; // R, G, B
            const size_t index = static_cast<size_t>(y) * width + x;
            input[index] = (pixel[2] / 255.0f - 0.5f) / 0.5f;             // B
            input[plane + index] = (pixel[1] / 255.0f - 0.5f) / 0.5f;     // G
            input[2 * plane + index] = (pixel[0] / 255.0f - 0.5f) / 0.5f; // R
        }
    }

    const std::vector<int64_t> shape = {1, 3, height, width};
    QString runError;
    if (!m_session.run(input, shape, output, outputShape, &runError)) {
        if (error)
            *error = QObject::tr("La inferencia de reconocimiento falló: %1").arg(runError);
        return false;
    }
    return true;
}

Recognition RecEngine::recognize(const QImage &lineCrop, int inputHeight)
{
    return recognizeImpl(lineCrop, inputHeight, false);
}

Recognition RecEngine::recognizeLanczos(const QImage &lineCrop, int inputHeight)
{
    return recognizeImpl(lineCrop, inputHeight, true);
}

Recognition RecEngine::recognizeImpl(const QImage &lineCrop, int inputHeight, bool lanczos)
{
    Recognition result;

    std::vector<float> output;
    std::vector<int64_t> outputShape;
    QString error;
    if (!runModel(lineCrop, inputHeight, &output, &outputShape, &error, lanczos)) {
        result.error = error;
        return result;
    }

    if (outputShape.size() < 2) {
        result.error = QObject::tr("Salida del modelo con forma inesperada.");
        return result;
    }

    const int64_t steps = outputShape[outputShape.size() - 2];
    const int64_t classes = outputShape[outputShape.size() - 1];
    if (steps <= 0 || classes <= 1
        || output.size() < static_cast<size_t>(steps) * static_cast<size_t>(classes)) {
        result.error = QObject::tr("Salida del modelo vacía.");
        return result;
    }

    QString text;
    QVector<double> charConfidences;
    double confidenceSum = 0.0;
    double minimumConfidence = 1.0;
    int kept = 0;
    int previous = -1;
    for (int64_t t = 0; t < steps; ++t) {
        const float *row = output.data() + t * classes;
        int best = 0;
        float bestValue = row[0];
        for (int64_t c = 1; c < classes; ++c) {
            if (row[c] > bestValue) {
                bestValue = row[c];
                best = static_cast<int>(c);
            }
        }
        if (best == 0) {
            previous = best; // blanco CTC: separa caracteres repetidos
            continue;
        }
        if (best == previous)
            continue;
        previous = best;

        const int index = best - 1;
        if (index >= 0 && index < m_dictionary.size())
            text.append(m_dictionary.at(index));
        const double value = std::clamp(static_cast<double>(bestValue), 0.0, 1.0);
        confidenceSum += value;
        minimumConfidence = std::min(minimumConfidence, value);
        charConfidences.append(value);
        ++kept;
    }

    result.ok = true;
    // Las confianzas se recortan igual que el texto para que cada una siga
    // cayendo sobre su carácter.
    int first = 0;
    while (first < text.size() && text.at(first).isSpace())
        ++first;
    int last = text.size();
    while (last > first && text.at(last - 1).isSpace())
        --last;
    result.text = text.mid(first, last - first);
    result.charConfidences = charConfidences.mid(first, last - first);
    result.confidence = kept > 0 ? confidenceSum / kept : 0.0;
    result.minimumConfidence = kept > 0 ? minimumConfidence : 0.0;
    return result;
}

QVector<Recognition> RecEngine::recognizeAlternatives(const QImage &lineCrop, int inputHeight,
                                                      int count)
{
    QVector<Recognition> results;
    count = std::clamp(count, 1, 4);
    Recognition primary = recognize(lineCrop, inputHeight);
    if (!primary.ok)
        return results;
    results.append(primary);
    if (count <= 1)
        return results;

    std::vector<float> output;
    std::vector<int64_t> outputShape;
    QString error;
    if (!runModel(lineCrop, inputHeight, &output, &outputShape, &error))
        return results;
    if (outputShape.size() < 2)
        return results;
    const int64_t steps = outputShape[outputShape.size() - 2];
    const int64_t classes = outputShape[outputShape.size() - 1];
    if (steps <= 0 || classes <= 1
        || output.size() < static_cast<size_t>(steps) * static_cast<size_t>(classes))
        return results;

    // Búsqueda por haces sobre la salida CTC. Cada prefijo guarda la
    // probabilidad de las rutas que terminan en blanco y de las que no: así se
    // pueden formar las segundas y terceras lecturas sin repetir caracteres.
    struct BeamState {
        double blank = 0.0;
        double nonBlank = 0.0;
    };
    const auto encode = [](int value) {
        QByteArray bytes(static_cast<int>(sizeof(int)), Qt::Uninitialized);
        std::memcpy(bytes.data(), &value, sizeof(int));
        return bytes;
    };
    const auto lastIndex = [](const QByteArray &key) {
        if (key.size() < static_cast<int>(sizeof(int)))
            return -1;
        int value = -1;
        std::memcpy(&value, key.constData() + key.size() - static_cast<int>(sizeof(int)),
                    sizeof(int));
        return value;
    };

    constexpr int kBeamWidth = 16;
    constexpr int kTopClasses = 6;
    QHash<QByteArray, BeamState> beams;
    beams.insert(QByteArray(), BeamState{0.0, 1.0});
    for (int64_t t = 0; t < steps; ++t) {
        const float *row = output.data() + t * classes;
        std::vector<std::pair<float, int>> top;
        top.reserve(static_cast<size_t>(classes));
        for (int64_t c = 0; c < classes; ++c)
            top.emplace_back(row[c], static_cast<int>(c));
        const size_t keep = std::min<size_t>(top.size(), kTopClasses);
        std::partial_sort(top.begin(), top.begin() + static_cast<std::ptrdiff_t>(keep), top.end(),
                          [](const auto &a, const auto &b) { return a.first > b.first; });

        QHash<QByteArray, BeamState> next;
        for (auto it = beams.constBegin(); it != beams.constEnd(); ++it) {
            const QByteArray &prefix = it.key();
            const BeamState state = it.value();
            const double total = state.blank + state.nonBlank;
            if (total <= 0.0)
                continue;
            const int last = lastIndex(prefix);
            for (size_t k = 0; k < keep; ++k) {
                const double p = std::clamp(static_cast<double>(top.at(k).first), 0.0, 1.0);
                const int c = top.at(k).second;
                if (p <= 1e-9)
                    continue;
                if (c == 0) {
                    next[prefix].blank += total * p;
                } else if (c == last) {
                    // La misma letra repetida se queda en el prefijo; separada
                    // por un blanco del modelo, se añade.
                    next[prefix].nonBlank += state.nonBlank * p;
                    next[prefix + encode(c)].nonBlank += state.blank * p;
                } else {
                    next[prefix + encode(c)].nonBlank += total * p;
                }
            }
        }
        if (next.isEmpty())
            break;
        if (next.size() > kBeamWidth) {
            std::vector<std::pair<double, QByteArray>> ranked;
            ranked.reserve(static_cast<size_t>(next.size()));
            for (auto it = next.constBegin(); it != next.constEnd(); ++it)
                ranked.emplace_back(it.value().blank + it.value().nonBlank, it.key());
            std::partial_sort(ranked.begin(), ranked.begin() + kBeamWidth, ranked.end(),
                              [](const auto &a, const auto &b) { return a.first > b.first; });
            QHash<QByteArray, BeamState> pruned;
            for (int k = 0; k < kBeamWidth; ++k)
                pruned.insert(ranked.at(static_cast<size_t>(k)).second,
                              next.value(ranked.at(static_cast<size_t>(k)).second));
            next = pruned;
        }
        beams = next;
    }

    struct Candidate {
        QString text;
        double score = 0.0;
    };
    QVector<Candidate> candidates;
    for (auto it = beams.constBegin(); it != beams.constEnd(); ++it) {
        const QByteArray &key = it.key();
        const int chars = key.size() / static_cast<int>(sizeof(int));
        QString text;
        for (int i = 0; i < chars; ++i) {
            int index = -1;
            std::memcpy(&index, key.constData() + i * static_cast<int>(sizeof(int)), sizeof(int));
            --index; // la clase 0 es el blanco CTC
            if (index >= 0 && index < m_dictionary.size())
                text.append(m_dictionary.at(index));
        }
        text = text.trimmed();
        if (text.isEmpty())
            continue;
        const double total = it.value().blank + it.value().nonBlank;
        // Media geométrica por carácter: una nota comparable entre lecturas de
        // distinta longitud, sin presentarla como la confianza de `recognize`.
        const double score = std::pow(std::clamp(total, 0.0, 1.0), 1.0 / std::max(1, chars));
        candidates.append({text, score});
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate &a, const Candidate &b) { return a.score > b.score; });

    QStringList seen;
    seen.append(primary.text.trimmed());
    for (const Candidate &candidate : candidates) {
        if (results.size() >= count)
            break;
        if (seen.contains(candidate.text))
            continue;
        seen.append(candidate.text);
        Recognition alternative;
        alternative.ok = true;
        alternative.text = candidate.text;
        alternative.confidence = candidate.score;
        alternative.minimumConfidence = candidate.score;
        results.append(alternative);
    }
    return results;
}

} // namespace et
