#include "OnnxOcrPlugin.h"

#include "LightFill.h"
#include "OcrCacheKey.h"
#include "core/ImageLoader.h"
#include "core/OcrSignRules.h"

#include <QCoreApplication>
#include <QPainter>
#include <QElapsedTimer>
#include <QFile>
#include <QMutexLocker>
#include <QStringList>
#include <QThread>
#include <QTransform>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <thread>
#include <utility>
#include <vector>

namespace et {
namespace {

using et::detail::lightFillBinary;

constexpr double kMinimumConfidence = 0.35;

/// Se incrementa cuando cambia el pipeline (baldosas, umbrales, heurísticas de
/// espacios): invalida las entradas de caché guardadas por una versión anterior.
constexpr int kPipelineVersion = 27;

/// El modelo inglés solo se usa para afinar puntuación sobre una línea ya
/// legible. Con confianza baja inventa texto en dibujos (leía "STONP" al 61 %
/// sobre una ilustración), así que se exige una lectura clara.
constexpr double kEnglishMinimumConfidence = 0.75;

/// En una palabra corta que mezcla letras y dígitos ("5O"), el dígito es casi
/// siempre una letra mal leída. Solo se corrigen las formas inequívocas.
QString fixShapeDigits(const QString &text)
{
    QString result;
    QString token;
    auto flush = [&result, &token] {
        if (token.size() <= 3) {
            bool hasLetter = false;
            bool hasDigit = false;
            for (const QChar character : token) {
                hasLetter = hasLetter || character.isLetter();
                hasDigit = hasDigit || character.isDigit();
            }
            if (hasLetter && hasDigit) {
                for (QChar &character : token) {
                    if (character == QLatin1Char('0'))
                        character = QLatin1Char('O');
                    else if (character == QLatin1Char('1'))
                        character = QLatin1Char('I');
                    else if (character == QLatin1Char('5'))
                        character = QLatin1Char('S');
                }
            }
        }
        result += token;
        token.clear();
    };

    for (const QChar character : text) {
        if (character.isLetterOrNumber() || character == QLatin1Char('\''))
            token += character;
        else {
            flush();
            result += character;
        }
    }
    flush();
    return result;
}

int countDigits(const QString &text)
{
    int digits = 0;
    for (const QChar character : text) {
        if (character.isDigit())
            ++digits;
    }
    return digits;
}

int countLetters(const QString &text)
{
    int letters = 0;
    for (const QChar character : text) {
        if (character.isLetter())
            ++letters;
    }
    return letters;
}

int countSpaces(const QString &text)
{
    return static_cast<int>(std::count(text.cbegin(), text.cend(), QLatin1Char(' ')));
}

/// Un par de dígitos dentro de una línea de palabras suele ser una letra
/// confundida (la S dibujada como 5, la O como 0) y no una cifra real.
bool hasConfusableDigits(const QString &text)
{
    const int digits = countDigits(text);
    return digits > 0 && digits <= 2 && countLetters(text) >= 4;
}

/// Letras acentuadas o signos de apertura del español: una línea así debe
/// reconocerla el modelo latino, que las incluye en su diccionario.
bool hasNonAsciiLetters(const QString &text)
{
    for (const QChar character : text) {
        if (character == QChar(0x00BF) || character == QChar(0x00A1))
            return true;
        if (character.unicode() > 0x7F && character.isLetter())
            return true;
    }
    return false;
}

bool containsCjk(const QString &text)
{
    for (const QChar character : text) {
        const ushort code = character.unicode();
        if ((code >= 0x3040 && code <= 0x30FF) || (code >= 0x3400 && code <= 0x9FFF)
            || (code >= 0xF900 && code <= 0xFAFF) || (code >= 0xAC00 && code <= 0xD7AF))
            return true;
    }
    return false;
}

/// La línea está escrita toda en mayúsculas.
bool isAllUpper(const QString &text)
{
    int letters = 0;
    for (const QChar character : text) {
        if (!character.isLetter())
            continue;
        if (character.isLower())
            return false;
        ++letters;
    }
    return letters > 0;
}

/// Letras y cifras, en mayúsculas: sirve para comparar dos lecturas sin
/// mirar espacios ni caja.
QString compactUpper(const QString &text)
{
    QString result;
    for (const QChar character : text) {
        if (character.isLetterOrNumber())
            result.append(character.toUpper());
    }
    return result;
}

/// Une las palabras reconocidas por separado conservando los signos de la
/// lectura completa que las palabras sueltas pierden (el punto de
/// «CHALLENGE.GOODLUCK»). Los espacios salen de las palabras; los signos que
/// faltan se copian de la línea original en su sitio. Devuelve vacío si las
/// letras no coinciden en orden: en ese caso la lectura por palabras no vale.
QString joinWordsKeepingPunctuation(const QString &original, const QStringList &words)
{
    QString compactJoined;
    QVector<int> starts;
    for (const QString &word : words) {
        // Una palabra suelta puede traer a su vez un espacio dentro: también
        // es un corte de palabra que hay que conservar.
        bool wordStart = true;
        for (const QChar character : word) {
            if (character.isSpace()) {
                wordStart = true;
                continue;
            }
            if (wordStart) {
                starts.append(compactJoined.size());
                wordStart = false;
            }
            compactJoined.append(character);
        }
    }
    if (compactJoined.isEmpty())
        return {};

    QString out;
    out.reserve(original.size() + words.size());
    int j = 0;
    int nextStart = 0;
    for (int i = 0; i < original.size(); ++i) {
        const QChar source = original.at(i);
        if (source.isSpace())
            continue;
        if (j < compactJoined.size()
            && source.toLower() == compactJoined.at(j).toLower()) {
            if (nextStart < starts.size() && starts.at(nextStart) == j) {
                // Sin espacio delante de un signo de apertura («"I ACCEPT»).
                if (!out.isEmpty() && !out.endsWith(QLatin1Char(' '))
                    && !QStringLiteral("\"'([{").contains(out.back()))
                    out.append(QLatin1Char(' '));
                ++nextStart;
            }
            out.append(compactJoined.at(j));
            ++j;
            continue;
        }
        // Signo de la lectura completa que la palabra suelta no trajo.
        if (!source.isLetter() && !source.isDigit()) {
            out.append(source);
            continue;
        }
        return {};
    }
    if (j != compactJoined.size())
        return {};
    return out.simplified();
}

int countLowercase(const QString &text)
{
    int lower = 0;
    for (const QChar character : text) {
        if (character.isLower())
            ++lower;
    }
    return lower;
}

/// Hangul: sílabas (AC00) y jamo (1100). El modelo CJK no las tiene.
bool containsHangul(const QString &text)
{
    for (const QChar character : text) {
        const ushort code = character.unicode();
        if ((code >= 0xAC00 && code <= 0xD7AF) || (code >= 0x1100 && code <= 0x11FF))
            return true;
    }
    return false;
}

/// Cirílico: ruso, ucraniano y bielorruso usan este bloque.
bool containsCyrillic(const QString &text)
{
    for (const QChar character : text) {
        const ushort code = character.unicode();
        if (code >= 0x0400 && code <= 0x04FF)
            return true;
    }
    return false;
}

/// Une cajas que están en la misma línea y se tocan o se pisan. El detector
/// devuelve a veces dos ventanas para una sola línea ladeada ("…ЭТО П" y
/// "ПОВЕРИТЬ!"): leerlas por separado pierde el texto que cae entre las dos.
/// Solo se unen cajas con el centro a media altura y sin hueco entre ellas.
void mergeSameLineBoxes(QVector<QRectF> *boxes, QVector<double> *angles)
{
    bool merged = true;
    while (merged) {
        merged = false;
        for (int i = 0; i < boxes->size() && !merged; ++i) {
            for (int j = i + 1; j < boxes->size(); ++j) {
                const QRectF first = boxes->at(i);
                const QRectF second = boxes->at(j);
                // Nunca se unen columnas verticales: dos columnas vecinas tienen
                // centros parecidos y se pegarían en una sola lectura.
                if (first.height() > first.width() * 1.2
                    || second.height() > second.width() * 1.2)
                    continue;
                const double minimumHeight = std::min(first.height(), second.height());
                if (minimumHeight <= 0.0)
                    continue;
                if (std::abs(first.center().y() - second.center().y()) > minimumHeight * 0.5)
                    continue;
                double gap = -1.0;
                if (second.left() > first.right())
                    gap = second.left() - first.right();
                else if (first.left() > second.right())
                    gap = first.left() - second.right();
                if (gap > minimumHeight * 0.25)
                    continue;
                const bool firstWider = first.width() >= second.width();
                const double angle = angles
                    ? angles->value(firstWider ? i : j, 0.0) : 0.0;
                (*boxes)[i] = first.united(second);
                if (angles && i < angles->size())
                    (*angles)[i] = angle;
                boxes->removeAt(j);
                if (angles && j < angles->size())
                    angles->removeAt(j);
                merged = true;
                break;
            }
        }
    }
}

/// El modelo base sale del chino y usa signos de ancho completo aunque la línea
/// sea inglesa ("GOING？"), y al revés: en una línea japonesa deja el signo
/// ASCII. Los signos se ajustan a la escritura de la línea: CJK sin hangul usa
/// ancho completo; latino y cirílico, ASCII. El hangul se queda como está
/// porque los cómics coreanos usan los dos.
QString normalizeScriptPunctuation(QString text)
{
    if (containsHangul(text))
        return text;
    if (containsCjk(text)) {
        text.replace(QLatin1Char('?'), QChar(0xFF1F));
        text.replace(QLatin1Char('!'), QChar(0xFF01));
    } else {
        text.replace(QChar(0xFF1F), QLatin1Char('?'));
        text.replace(QChar(0xFF01), QLatin1Char('!'));
    }
    return text;
}

/// El modelo de reconocimiento chino no emite el carácter espacio, así que en
/// texto latino las palabras llegan pegadas. Se localizan los huecos reales de
/// tinta y se reconoce cada palabra por separado.
struct WordSegment {
    int left = 0;
    int right = 0;
};

bool hasOnlyLatinScript(const QString &text)
{
    for (const QChar character : text) {
        const ushort code = character.unicode();
        if ((code >= 0x0590 && code <= 0x06FF)     // hebreo/árabe
            || (code >= 0x0900 && code <= 0x0DFF)  // índicas
            || (code >= 0x3040 && code <= 0x30FF)  // japonés
            || (code >= 0x4E00 && code <= 0x9FFF)  // chino
            || (code >= 0xAC00 && code <= 0xD7AF)) // coreano
            return false;
    }
    return true;
}

int otsuThreshold(const QImage &gray)
{
    int histogram[256] = {0};
    const int width = gray.width();
    const int height = gray.height();
    for (int y = 0; y < height; ++y) {
        const uchar *line = gray.constScanLine(y);
        for (int x = 0; x < width; ++x)
            ++histogram[line[x]];
    }
    const double total = static_cast<double>(width) * height;
    double sum = 0.0;
    for (int i = 0; i < 256; ++i)
        sum += i * histogram[i];
    double backgroundWeight = 0.0;
    double backgroundSum = 0.0;
    double bestVariance = -1.0;
    int threshold = 127;
    for (int i = 0; i < 256; ++i) {
        backgroundWeight += histogram[i];
        if (backgroundWeight <= 0.0)
            continue;
        const double foregroundWeight = total - backgroundWeight;
        if (foregroundWeight <= 0.0)
            break;
        backgroundSum += i * histogram[i];
        const double meanBackground = backgroundSum / backgroundWeight;
        const double meanForeground = (sum - backgroundSum) / foregroundWeight;
        const double variance = backgroundWeight * foregroundWeight
                                * (meanBackground - meanForeground) * (meanBackground - meanForeground);
        if (variance > bestVariance) {
            bestVariance = variance;
            threshold = i;
        }
    }
    return threshold;
}

bool darkPixelsAreInk(const QImage &gray, int threshold)
{
    qint64 dark = 0;
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *line = gray.constScanLine(y);
        for (int x = 0; x < gray.width(); ++x) {
            if (line[x] <= threshold)
                ++dark;
        }
    }
    return dark * 2 <= static_cast<qint64>(gray.width()) * gray.height();
}

/// Recorta la línea a sus filas con tinta. La caja del detector es más
/// estrecha que la letra: con un relleno fijo se recortaba el texto grande y
/// se dejaba demasiado aire en el pequeño.
QRect textCropRect(const QImage &image, const QRect &box)
{
    // La caja del detector es más fina que la letra en una línea horizontal
    // (el modelo DB adelgaza el trazo), pero en un rótulo ladeado la caja
    // axis-aligned ya es alta porque envuelve el giro. Expandir siempre por
    // toda la altura metía las líneas vecinas en el recorte: el título
    // "THE MOON" se leía como una sola mancha y se perdía la nota pequeña.
    const double aspect = box.height() > 0 ? double(box.width()) / box.height() : 0.0;
    int padX = 0;
    int padY = 0;
    if (aspect >= 3.5) {
        // Línea horizontal normal: la caja del detector es más fina que la
        // letra y el margen generoso de siempre conserva signos y acentos.
        if (box.height() <= 20)
            padX = padY = std::clamp(std::max(4, box.height()), 4, 240);
        else
            // En letra grande la caja del detector mide cerca de la mitad del
            // glifo: un margen fijo de 15 px cortaba el trazo por arriba,
            // abajo y en los extremos, y la comparación de tipografías recibía
            // letras mutiladas. El margen crece con la caja.
            padX = padY = std::clamp(int(std::lround(box.height() * 0.8)), 4, 200);
    } else {
        padX = std::clamp(int(std::lround(std::min(box.height() * 0.5,
                                                   box.width() * 0.15))),
                          4, 120);
        padY = std::clamp(int(std::lround(box.height() * 0.18)), 4, 120);
    }
    QRect window = box.adjusted(-padX, -padY, padX, padY);
    window &= image.rect();
    if (window.isEmpty())
        return box.intersected(image.rect());

    const QImage crop = image.copy(window);
    const QImage gray = crop.convertToFormat(QImage::Format_Grayscale8);
    int threshold = otsuThreshold(gray);
    const bool darkIsInk = darkPixelsAreInk(gray, threshold);
    // Un fondo con degradado (el brillo naranja del watermark) hace que Otsu
    // separe negro de naranja en vez de texto de fondo. Se acerca el umbral al
    // punto medio para que solo cuente la tinta clara u oscura de verdad.
    if (darkIsInk)
        threshold = std::min(std::max(threshold, 64), 128);
    else
        threshold = std::max(threshold, 128);

    // Columnas que son una raya vertical (borde de viñeta, marco): si se
    // cuentan como tinta, todas las filas parecen ocupadas y el recorte no se
    // ajusta a la línea. Se ignoran solo si son minoría.
    QVector<int> columnInk(gray.width(), 0);
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *line = gray.constScanLine(y);
        for (int x = 0; x < gray.width(); ++x) {
            const bool isInk = darkIsInk ? (line[x] <= threshold) : (line[x] > threshold);
            if (isInk)
                ++columnInk[x];
        }
    }
    QVector<bool> ignoreColumn(gray.width(), false);
    int ignored = 0;
    if (gray.height() >= 12) {
        for (int x = 0; x < gray.width(); ++x) {
            if (columnInk.at(x) * 4 >= gray.height() * 3) {
                ignoreColumn[x] = true;
                ++ignored;
            }
        }
        if (ignored * 10 > gray.width() * 3)
            ignoreColumn.fill(false);
    }

    // Filas con tinta, tolerando huecos internos de dos filas (acentos, puntos
    // de la i). La ventana puede incluir la línea vecina, así que se elige la
    // banda de tinta que contiene el centro de la caja detectada.
    QVector<int> inkRows;
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *line = gray.constScanLine(y);
        int ink = 0;
        for (int x = 0; x < gray.width(); ++x) {
            if (ignoreColumn.at(x))
                continue;
            const bool isInk = darkIsInk ? (line[x] <= threshold) : (line[x] > threshold);
            if (isInk)
                ++ink;
        }
        inkRows.append(ink >= 2 ? 1 : 0);
    }

    const int centerRow = std::clamp(box.center().y() - window.top(), 0, crop.height() - 1);
    int firstRow = -1;
    int lastRow = -1;
    for (int y = centerRow; y >= 0; --y) {
        if (inkRows.at(y)) {
            firstRow = y;
            continue;
        }
        if (firstRow >= 0 && (firstRow - y) > 2)
            break;
    }
    for (int y = centerRow; y < crop.height(); ++y) {
        if (inkRows.at(y)) {
            lastRow = y;
            continue;
        }
        if (lastRow >= 0 && (y - lastRow) > 2)
            break;
    }
    if (firstRow < 0 && lastRow < 0)
        return window;
    if (firstRow < 0)
        firstRow = lastRow;
    if (lastRow < 0)
        lastRow = firstRow;
    if (lastRow <= firstRow)
        return window;

    const int margin = std::max(2, (lastRow - firstRow + 1) / 10);
    const int top = std::max(0, firstRow - margin);
    const int height = std::min(crop.height() - top, lastRow - firstRow + 1 + 2 * margin);
    int left = window.left();
    int width = crop.width();
    // Ajuste horizontal a la tinta de la banda elegida: en rótulos grandes la
    // caja del detector también queda corta a los lados, y una «G» o una «E»
    // recortadas rompen la forma que compara el buscador de tipografías. En
    // letra pequeña el recorte calibrado se conserva tal cual, salvo que haya
    // que quitar una raya vertical: el modelo la leía como un corchete delante
    // del texto ("[lettering").
    if (ignored > 0 || box.height() > 20) {
        int firstColumn = -1;
        int lastColumn = -1;
        for (int x = 0; x < gray.width(); ++x) {
            if (ignoreColumn.at(x))
                continue;
            bool columnHasInk = false;
            for (int y = top; y < top + height && !columnHasInk; ++y) {
                const uchar value = gray.constScanLine(y)[x];
                columnHasInk = darkIsInk ? (value <= threshold) : (value > threshold);
            }
            if (columnHasInk) {
                if (firstColumn < 0)
                    firstColumn = x;
                lastColumn = x;
            }
        }
        if (firstColumn >= 0 && lastColumn > firstColumn) {
            const int marginX = std::max(2, height / 10);
            const int from = std::max(0, firstColumn - marginX);
            const int to = std::min(gray.width() - 1, lastColumn + marginX);
            left = window.left() + from;
            width = to - from + 1;
        }
    }
    return QRect(left, window.top() + top, width, height);
}

/// Añade un margen blanco al recorte. PP-OCR se entrenó con recortes que llevan
/// papel alrededor: sin ese margen, el primer y el último glifo de una columna
/// llegan cortados y se leen mal (一 como よ, ？ como ：, o un signo de más al
/// final). El margen no cambia el bloque, solo lo que ve el modelo.
QImage withWhiteMargin(const QImage &crop, double fraction)
{
    if (crop.isNull())
        return crop;
    const int marginY = std::max(2, int(std::lround(crop.height() * fraction)));
    const int marginX = std::max(2, int(std::lround(crop.height() * fraction * 0.5)));
    QImage padded(crop.width() + 2 * marginX, crop.height() + 2 * marginY,
                  QImage::Format_RGB32);
    padded.fill(Qt::white);
    QPainter painter(&padded);
    painter.drawImage(marginX, marginY, crop);
    painter.end();
    return padded;
}

/// Máscara de la tinta de color: letras saturadas sobre un fondo de otro
/// color (relleno naranja con contorno blanco sobre fondo rosa, rótulo rojo
/// sobre fondo azul oscuro). El gris mezcla las letras con el fondo y el
/// modelo lee manchas; aquí queda solo lo que tiene color propio y se separa
/// del color del borde del recorte. Devuelve nulo si no hay tinta de color
/// suficiente (texto negro normal sobre blanco).
QImage coloredInkBinary(const QImage &crop)
{
    if (crop.isNull() || crop.width() < 8 || crop.height() < 4)
        return {};
    const QImage rgb = crop.convertToFormat(QImage::Format_RGB32);
    const int width = rgb.width();
    const int height = rgb.height();
    if (width < 8 || height < 4)
        return {};
    // Color del papel: el color más frecuente del recorte (cuantizado a 4 bits
    // por canal). El marco puede ser todo letra cuando el recorte es ajustado;
    // el color dominante es el fondo aunque haya texto pegado a los bordes.
    int bins[16 * 16 * 16] = {0};
    for (int y = 0; y < height; ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        for (int x = 0; x < width; ++x) {
            const int bin = ((qRed(line[x]) >> 4) << 8) | ((qGreen(line[x]) >> 4) << 4)
                            | (qBlue(line[x]) >> 4);
            ++bins[bin];
        }
    }
    int bestBin = 0;
    for (int i = 1; i < 16 * 16 * 16; ++i) {
        if (bins[i] > bins[bestBin])
            bestBin = i;
    }
    const int binR = (bestBin >> 8) & 15;
    const int binG = (bestBin >> 4) & 15;
    const int binB = bestBin & 15;
    qint64 sumR = 0, sumG = 0, sumB = 0, samples = 0;
    for (int y = 0; y < height; ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        for (int x = 0; x < width; ++x) {
            const QRgb pixel = line[x];
            if (((qRed(pixel) >> 4) == binR) && ((qGreen(pixel) >> 4) == binG)
                && ((qBlue(pixel) >> 4) == binB)) {
                sumR += qRed(pixel);
                sumG += qGreen(pixel);
                sumB += qBlue(pixel);
                ++samples;
            }
        }
    }
    const int backgroundR = samples ? int(sumR / samples) : 255;
    const int backgroundG = samples ? int(sumG / samples) : 255;
    const int backgroundB = samples ? int(sumB / samples) : 255;
    QImage binary(width, height, QImage::Format_Grayscale8);
    binary.fill(255);
    int ink = 0;
    for (int y = 0; y < height; ++y) {
        const QRgb *source = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        uchar *target = binary.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const QRgb pixel = source[x];
            const int high = std::max({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            const int low = std::min({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            if (high < 70 || high - low < 40)
                continue; // gris o papel: no es tinta de color
            const int distance = std::abs(qRed(pixel) - backgroundR)
                + std::abs(qGreen(pixel) - backgroundG)
                + std::abs(qBlue(pixel) - backgroundB);
            if (distance < 80)
                continue; // del color del fondo
            target[x] = 0;
            ++ink;
        }
    }
    const qint64 total = static_cast<qint64>(width) * height;
    if (qEnvironmentVariableIsSet("ET_OCR_DEBUG"))
        fprintf(stderr, "OCRMASK %dx%d bg=%d,%d,%d ink=%lld/%lld\n", width, height,
                backgroundR, backgroundG, backgroundB, static_cast<long long>(ink),
                static_cast<long long>(total));
    if (ink * 100 < total * 2 || ink * 100 > total * 60)
        return {};
    return binary;
}

/// Máscara de tinta de color de la página completa, para pasadas de detección.
/// Fondo blanco y tinta de color en negro. Sirve para rótulos rojos, naranjas
/// o amarillos sobre fondo oscuro, donde en gris el texto casi no tiene
/// contraste y el detector no lo ve. Devuelve nulo si la tinta de color es muy
/// escasa (un icono) o casi toda la página.
QImage coloredDetectionMask(const QImage &image, double *inkFraction = nullptr)
{
    if (inkFraction)
        *inkFraction = 0.0;
    if (image.isNull() || image.width() < 8 || image.height() < 8)
        return {};
    const QImage rgb = image.convertToFormat(QImage::Format_RGB32);
    const int width = rgb.width();
    const int height = rgb.height();
    int bins[16 * 16 * 16] = {0};
    const int step = std::max(1, std::max(width, height) / 512);
    for (int y = 0; y < height; y += step) {
        const QRgb *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        for (int x = 0; x < width; x += step) {
            const QRgb pixel = line[x];
            const int bin = ((qRed(pixel) >> 4) << 8) | ((qGreen(pixel) >> 4) << 4)
                            | (qBlue(pixel) >> 4);
            ++bins[bin];
        }
    }
    int bestBin = 0;
    for (int i = 1; i < 16 * 16 * 16; ++i) {
        if (bins[i] > bins[bestBin])
            bestBin = i;
    }
    const int binR = (bestBin >> 8) & 15;
    const int binG = (bestBin >> 4) & 15;
    const int binB = bestBin & 15;
    qint64 sumR = 0, sumG = 0, sumB = 0, samples = 0;
    for (int y = 0; y < height; y += step) {
        const QRgb *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        for (int x = 0; x < width; x += step) {
            const QRgb pixel = line[x];
            if (((qRed(pixel) >> 4) == binR) && ((qGreen(pixel) >> 4) == binG)
                && ((qBlue(pixel) >> 4) == binB)) {
                sumR += qRed(pixel);
                sumG += qGreen(pixel);
                sumB += qBlue(pixel);
                ++samples;
            }
        }
    }
    const int bgR = samples ? int(sumR / samples) : 255;
    const int bgG = samples ? int(sumG / samples) : 255;
    const int bgB = samples ? int(sumB / samples) : 255;
    QImage mask(width, height, QImage::Format_Grayscale8);
    mask.fill(255);
    qint64 ink = 0;
    for (int y = 0; y < height; ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        uchar *out = mask.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const QRgb pixel = line[x];
            const int high = std::max({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            const int low = std::min({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            if (high < 80 || high - low < 40)
                continue;
            if (std::abs(qRed(pixel) - bgR) + std::abs(qGreen(pixel) - bgG)
                    + std::abs(qBlue(pixel) - bgB)
                < 100)
                continue;
            out[x] = 0;
            ++ink;
        }
    }
    const double fraction = double(ink) / (double(width) * height);
    if (inkFraction)
        *inkFraction = fraction;
    if (fraction < 0.02 || fraction > 0.55)
        return {};
    return mask;
}

/// Léxicos de palabras frecuentes (japonés, coreano y chino) para elegir
/// entre lecturas alternativas del modelo CTC. Los archivos están en
/// plugins/onnx_ocr/data/ (origen hermitdave/FrequencyWords, MIT) y se copian
/// junto a los modelos. Cada palabra pesa según su posición: las muy frecuentes
/// pesan 1, las medias 0,7 y las raras 0,45.
const QHash<QString, double> &lexiconWords(const QString &name)
{
    static QHash<QString, QHash<QString, double>> cache;
    const auto found = cache.constFind(name);
    if (found != cache.constEnd())
        return found.value();
    QHash<QString, double> words;
    const QString path = QCoreApplication::applicationDirPath() + QStringLiteral("/models/lexicon_")
        + name + QStringLiteral(".txt");
    QFile file(path);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream stream(&file);
        stream.setEncoding(QStringConverter::Utf8);
        int rank = 0;
        while (!stream.atEnd()) {
            const QString word = stream.readLine().trimmed();
            if (word.isEmpty() || word.startsWith(QLatin1Char('#')))
                continue;
            const double weight = rank < 3000 ? 1.0 : (rank < 8000 ? 0.7 : 0.45);
            words.insert(word, weight);
            ++rank;
        }
    }
    return cache.insert(name, words).value();
}

/// Tabla de formas simplificadas chinas a formas japonesas (shinjitai) para
/// lecturas con kana (data/kanji_ja.txt). Solo sustituye caracteres sueltos.
const QHash<QChar, QChar> &japaneseKanjiMap()
{
    static QHash<QChar, QChar> map;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        QFile file(QCoreApplication::applicationDirPath()
                   + QStringLiteral("/models/kanji_ja.txt"));
        if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QTextStream stream(&file);
            stream.setEncoding(QStringConverter::Utf8);
            while (!stream.atEnd()) {
                const QString line = stream.readLine().trimmed();
                if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
                    continue;
                const QStringList parts = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
                if (parts.size() == 2 && parts.at(0).size() == 1 && parts.at(1).size() == 1)
                    map.insert(parts.at(0).at(0), parts.at(1).at(0));
            }
        }
    }
    return map;
}

/// Corrige ortografía japonesa en lecturas con kana: kanji simplificados que
/// el modelo copia del chino (强->強, 视->視) y la partícula だ que el modelo
/// escribe en katakana tras ん (手強いんダ -> 手強いんだ).
QString normalizeJapaneseOrthography(QString text)
{
    bool hasKana = false;
    bool hasHiragana = false;
    for (const QChar ch : text) {
        const ushort u = ch.unicode();
        if ((u >= 0x3040 && u <= 0x30FF) || (u >= 0xFF66 && u <= 0xFF9F))
            hasKana = true;
        if (u >= 0x3040 && u <= 0x309F)
            hasHiragana = true;
    }
    if (!hasKana)
        return text;
    const QHash<QChar, QChar> &map = japaneseKanjiMap();
    for (int i = 0; i < text.size(); ++i) {
        const auto it = map.constFind(text.at(i));
        if (it != map.constEnd())
            text[i] = it.value();
    }
    if (hasHiragana) {
        for (int i = 1; i < text.size(); ++i) {
            if (text.at(i - 1) != QChar(0x3093))
                continue;
            if (text.at(i) == QChar(0x30C0))
                text[i] = QChar(0x3060);
            else if (text.at(i) == QChar(0x30BF))
                text[i] = QChar(0x305F);
        }
    }
    return text;
}

/// Cobertura léxica de un texto: fracción de letras y cifras que se pueden
/// segmentar en palabras del léxico, ponderada por frecuencia de cada palabra.
/// Devuelve -1 si el léxico no está cargado.
double lexiconCoverage(const QString &text, const QHash<QString, double> &words)
{
    if (words.isEmpty())
        return -1.0;
    QString run;
    double covered = 0.0;
    int total = 0;
    const auto flushRun = [&run, &words, &covered, &total]() {
        const int length = run.size();
        if (length <= 0)
            return;
        QVector<double> dp(length + 1, 0.0);
        for (int i = 1; i <= length; ++i) {
            dp[i] = dp[i - 1];
            for (int w = 1; w <= 8 && w <= i; ++w) {
                const auto it = words.constFind(run.mid(i - w, w));
                if (it != words.constEnd())
                    dp[i] = std::max(dp[i], dp[i - w] + it.value() * w);
            }
        }
        covered += dp[length];
        total += length;
        run.clear();
    };
    for (const QChar ch : text) {
        if (ch.isLetterOrNumber())
            run.append(ch);
        else
            flushRun();
    }
    flushRun();
    return total > 0 ? covered / total : -1.0;
}

/// Máscara de tinta neutra: quita el color del recorte y deja solo los trazos
/// grises o negros. Sirve cuando un trazo de color (un círculo rojo dibujado a
/// mano, un subrayado, un fondo de globo de color) cruza o rodea texto negro:
/// en gris el color también es tinta y tapa las letras. Solo se aplica si el
/// recorte tiene color de verdad; un escaneo en blanco y negro no entra.
QImage neutralInkBinary(const QImage &crop)
{
    if (crop.isNull() || crop.width() < 8 || crop.height() < 4)
        return {};
    const QImage rgb = crop.convertToFormat(QImage::Format_RGB32);
    const int width = rgb.width();
    const int height = rgb.height();
    const qint64 total = static_cast<qint64>(width) * height;
    qint64 colored = 0;
    QImage gray(width, height, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        const QRgb *source = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        uchar *target = gray.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const QRgb pixel = source[x];
            const int high = std::max({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            const int low = std::min({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            if (high - low >= 45)
                ++colored;
            target[x] = static_cast<uchar>((qRed(pixel) * 299 + qGreen(pixel) * 587
                                            + qBlue(pixel) * 114) / 1000);
        }
    }
    if (colored * 100 < total * 2 || colored * 100 > total * 85)
        return {};
    const int threshold = otsuThreshold(gray);
    const bool darkIsInk = darkPixelsAreInk(gray, threshold);
    QImage binary(width, height, QImage::Format_Grayscale8);
    binary.fill(255);
    qint64 ink = 0;
    for (int y = 0; y < height; ++y) {
        const QRgb *source = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        const uchar *grayRow = gray.constScanLine(y);
        uchar *target = binary.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const QRgb pixel = source[x];
            const int high = std::max({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            const int low = std::min({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            if (high - low >= 45)
                continue; // trazo de color: no es texto
            const bool isInk = darkIsInk ? (grayRow[x] <= threshold)
                                         : (grayRow[x] > threshold);
            if (isInk) {
                target[x] = 0;
                ++ink;
            }
        }
    }
    if (ink * 100 < total * 2 || ink * 100 > total * 60)
        return {};
    return binary;
}

/// Tramos de tinta por columnas del recorte ya horizontal: cada tramo es una
/// zona con tinta separada de la siguiente por al menos una columna vacía.
struct InkRuns {
    QVector<QPair<int, int>> runs;
    QVector<int> widths;
    int medianWidth = 0;
};

InkRuns inkColumnRuns(const QImage &crop)
{
    InkRuns result;
    if (crop.isNull() || crop.width() < 8 || crop.height() < 4)
        return result;
    const QImage gray = crop.convertToFormat(QImage::Format_Grayscale8);
    int threshold = otsuThreshold(gray);
    // Una máscara ya binaria (0 y 255) deja a Otsu en un extremo y entonces
    // ninguna columna cuenta como tinta.
    if (threshold <= 8 || threshold >= 247)
        threshold = 128;
    const bool darkIsInk = darkPixelsAreInk(gray, threshold);
    int start = -1;
    for (int x = 0; x < gray.width(); ++x) {
        int ink = 0;
        for (int y = 0; y < gray.height(); ++y) {
            const uchar value = gray.constScanLine(y)[x];
            const bool isInk = darkIsInk ? (value < threshold) : (value > threshold);
            if (isInk)
                ++ink;
        }
        if (ink > 0) {
            if (start < 0)
                start = x;
        } else if (start >= 0) {
            result.runs.append({start, x - 1});
            start = -1;
        }
    }
    if (start >= 0)
        result.runs.append({start, gray.width() - 1});
    result.widths.reserve(result.runs.size());
    for (const QPair<int, int> &run : result.runs)
        result.widths.append(run.second - run.first + 1);
    if (!result.widths.isEmpty()) {
        QVector<int> sorted = result.widths;
        std::sort(sorted.begin(), sorted.end());
        result.medianWidth = sorted.at(sorted.size() / 2);
    }
    return result;
}

/// ¿El último trazo de tinta es una mota pequeña pegada al final de la línea?
/// Sirve para distinguir el punto chino «。» del signo «！» que el modelo lee
/// cuando el relleno de color engorda el punto.
bool trailingInkIsSmallDot(const QImage &crop)
{
    const QImage gray = crop.convertToFormat(QImage::Format_Grayscale8);
    int threshold = otsuThreshold(gray);
    if (threshold <= 8 || threshold >= 247)
        threshold = 128;
    const bool darkIsInk = darkPixelsAreInk(gray, threshold);
    const auto isInk = [&gray, threshold, darkIsInk](int x, int y) {
        const uchar value = gray.constScanLine(y)[x];
        return darkIsInk ? (value < threshold) : (value > threshold);
    };
    int left = gray.width();
    int right = -1;
    int top = gray.height();
    int bottom = -1;
    for (int y = 0; y < gray.height(); ++y) {
        for (int x = 0; x < gray.width(); ++x) {
            if (!isInk(x, y))
                continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    }
    if (right < left || bottom < top)
        return false;
    const int textHeight = bottom - top + 1;
    // Se mira el extremo derecho de la tinta: la última columna del signo no
    // la toca la letra anterior aunque estén pegadas. Una «！» llega con su
    // barra vertical a lo alto; un punto o una onda final ocupan solo una
    // franja baja en esa zona.
    const int band = std::max(1, textHeight / 6);
    const int bandLeft = std::max(left, right - band + 1);
    int lastTop = gray.height();
    int lastBottom = -1;
    for (int y = 0; y < gray.height(); ++y) {
        for (int x = bandLeft; x <= right; ++x) {
            if (!isInk(x, y))
                continue;
            lastTop = std::min(lastTop, y);
            lastBottom = std::max(lastBottom, y);
        }
    }
    const int markHeight = lastBottom >= lastTop ? lastBottom - lastTop + 1 : 0;
    if (qEnvironmentVariableIsSet("ET_OCR_DEBUG"))
        fprintf(stderr, "OCRDOT textH=%d markH=%d band=%d\n", textHeight, markHeight, band);
    if (lastBottom < lastTop)
        return false;
    return markHeight * 2 <= textHeight;
}

/// Signo CJK que el modelo omitió al final de la línea. Con algunas fuentes el
/// «。» o el «！」 quedan separados de la última letra y la lectura los pierde,
/// aunque la tinta los tiene: un tramo estrecho y separado al final. Si la
/// tinta del tramo es baja, es «。»; si ocupa la altura de la letra, «！」.
QChar trailingCjkSign(const QImage &crop)
{
    const InkRuns runs = inkColumnRuns(crop);
    if (runs.runs.size() < 2 || runs.medianWidth <= 0)
        return QChar();
    const QPair<int, int> last = runs.runs.last();
    const int width = last.second - last.first + 1;
    if (width * 2 > runs.medianWidth)
        return QChar();
    const int gap = last.first - runs.runs.at(runs.runs.size() - 2).second - 1;
    if (gap < std::max(2, runs.medianWidth / 8))
        return QChar();
    const QImage gray = crop.convertToFormat(QImage::Format_Grayscale8);
    const int threshold = otsuThreshold(gray);
    const bool darkIsInk = darkPixelsAreInk(gray, threshold);
    int top = gray.height();
    int bottom = -1;
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *row = gray.constScanLine(y);
        for (int x = last.first; x <= last.second; ++x) {
            const bool ink = darkIsInk ? (row[x] < threshold) : (row[x] > threshold);
            if (!ink)
                continue;
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    }
    if (bottom < top)
        return QChar();
    const int inkHeight = bottom - top + 1;
    if (inkHeight * 10 >= gray.height() * 55)
        return QChar(0xFF01); // ！
    if (inkHeight * 2 <= gray.height())
        return QChar(0x3002); // 。
    return QChar();
}

/// Ancho de tinta del signo que el modelo puso en `position`: se busca el tramo
/// que cae en su celda, contando que todos los caracteres de la línea ocupan lo
/// mismo. Devuelve 0 si no hay tramo claro.
int pauseCellWidth(const InkRuns &runs, int cropWidth, int position, int textLength)
{
    if (runs.runs.isEmpty() || cropWidth <= 0 || textLength <= 0 || position < 0)
        return 0;
    const int centre = int(std::lround(cropWidth * (position + 0.5) / textLength));
    for (const QPair<int, int> &run : runs.runs) {
        if (centre >= run.first && centre <= run.second)
            return run.second - run.first + 1;
    }
    return 0;
}

/// Pausa escrita con puntos: cinco o más trazos seguidos, todos más estrechos
/// que una letra y con separación parecida. Es la rama (a) de la regla de
/// signos; la rama (b) usa la confianza del carácter y el ancho de su hueco.
bool hasPauseDotRun(const InkRuns &runs)
{
    if (runs.runs.size() < 6 || runs.medianWidth < 6)
        return false;
    int chain = 0;
    for (int index = 1; index < runs.runs.size(); ++index) {
        const int width = runs.widths.at(index);
        const int gap = runs.runs.at(index).first - runs.runs.at(index - 1).second - 1;
        const bool looksLikeDot = width > 0 && width * 10 <= runs.medianWidth * 6;
        const bool regular = gap >= 1 && gap * 10 <= runs.medianWidth * 7;
        chain = (looksLikeDot && regular) ? chain + 1 : 0;
        if (chain >= 5)
            return true;
    }
    return false;
}

/// Cuenta los signos de un texto (todo lo que no es letra, dígito ni espacio).
/// Sirve para comparar dos lecturas que solo difieren en la puntuación.
int punctuationKeptCount(const QString &text)
{
    int count = 0;
    for (const QChar character : text) {
        if (!character.isLetterOrNumber() && !character.isSpace())
            ++count;
    }
    return count;
}

/// Cuenta los caracteres CJK de un texto. Sirve para comparar dos lecturas del
/// mismo recorte: una escala mayor no debe perder glifos.
int countCjkChars(const QString &text)
{
    int count = 0;
    for (const QChar character : text) {
        const ushort code = character.unicode();
        if ((code >= 0x3040 && code <= 0x30FF)      // kana
            || (code >= 0x3400 && code <= 0x4DBF)   // hanzi extendido
            || (code >= 0x4E00 && code <= 0x9FFF)   // hanzi
            || (code >= 0xF900 && code <= 0xFAFF))  // compatibilidad
            ++count;
    }
    return count;
}

/// Parte una caja que el detector devolvió como varias líneas pegadas. En un
/// globo con renglones juntos, la mancha del mapa de probabilidad cubre todo el
/// texto y sale una sola caja: el recorte se queda con una línea y el resto se
/// pierde. Las filas sin tinta dentro de la caja separan los renglones sin
/// volver a pasar el modelo.
QVector<QRect> splitStackedLines(const QImage &image, const QRect &box)
{
    QVector<QRect> lines;
    // Una columna vertical no se parte por filas: se lee girada.
    if (box.width() < 12 || box.height() < 14 || box.height() > box.width() * 1.2)
        return lines;
    const QRect area = box.intersected(image.rect());
    if (area.isEmpty())
        return lines;
    const QImage gray = image.copy(area).convertToFormat(QImage::Format_Grayscale8);
    if (gray.isNull())
        return lines;
    const int threshold = otsuThreshold(gray);
    const bool darkIsInk = darkPixelsAreInk(gray, threshold);

    // Tinta por fila. Una fila vacía dentro de una línea no cuenta (acento de
    // una mayúscula, hueco entre el punto y la i); tres seguidas sí separan.
    const int minimumInk = std::max(5, gray.width() / 5);
    QVector<QPair<int, int>> bands;
    int bandTop = -1;
    int bandBottom = -1;
    int emptyRun = 0;
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *row = gray.constScanLine(y);
        int ink = 0;
        for (int x = 0; x < gray.width(); ++x) {
            const bool isInk = darkIsInk ? (row[x] < threshold) : (row[x] > threshold);
            if (isInk)
                ++ink;
        }
        if (ink >= minimumInk) {
            if (bandTop < 0)
                bandTop = y;
            bandBottom = y;
            emptyRun = 0;
        } else if (bandTop >= 0) {
            ++emptyRun;
            if (emptyRun > 2) {
                bands.append({bandTop, bandBottom});
                bandTop = -1;
                emptyRun = 0;
            }
        }
    }
    if (bandTop >= 0)
        bands.append({bandTop, bandBottom});
    if (bands.size() < 2 || bands.size() > 12)
        return lines;

    // Un renglón muy bajo es un signo suelto (comillas, puntos suspensivos):
    // se queda con la línea que tiene al lado en vez de ser un bloque propio.
    QVector<int> heights;
    heights.reserve(bands.size());
    for (const QPair<int, int> &band : bands)
        heights.append(band.second - band.first + 1);
    std::sort(heights.begin(), heights.end());
    const int median = heights.at(heights.size() / 2);
    if (median < 6)
        return lines;
    QVector<QPair<int, int>> kept;
    for (int index = 0; index < bands.size(); ++index) {
        QPair<int, int> band = bands.at(index);
        if (band.second - band.first + 1 < std::max(4, median * 2 / 5)) {
            if (!kept.isEmpty())
                kept.last().second = band.second;
            else if (index + 1 < bands.size())
                bands[index + 1].first = band.first;
            continue;
        }
        kept.append(band);
    }
    if (kept.size() < 2)
        return lines;

    for (const QPair<int, int> &band : kept) {
        // Ancho ajustado a la tinta del renglón: así no entra la línea vecina.
        int left = gray.width();
        int right = -1;
        for (int y = band.first; y <= band.second; ++y) {
            const uchar *row = gray.constScanLine(y);
            for (int x = 0; x < gray.width(); ++x) {
                const bool isInk = darkIsInk ? (row[x] < threshold) : (row[x] > threshold);
                if (!isInk)
                    continue;
                left = std::min(left, x);
                right = std::max(right, x);
            }
        }
        if (right - left < 8)
            continue;
        const int padding = std::max(1, (band.second - band.first + 1) / 8);
        const int top = std::max(0, band.first - padding);
        const int bottom = std::min(gray.height() - 1, band.second + padding);
        const QRect line(area.left() + left, area.top() + top, right - left + 1,
                         bottom - top + 1);
        lines.append(line.intersected(image.rect()));
    }
    return lines.size() >= 2 ? lines : QVector<QRect>();
}

/// Caja de una columna vertical ajustada a la tinta. El detector devuelve a
/// veces una franja fina dentro de la columna, o una caja tan ancha que incluye
/// la columna vecina. Se toma el tramo de tinta que contiene el centro de la
/// caja: sin esto se recortaba medio glifo o se leían dos columnas a la vez.
QRect columnCropRect(const QImage &image, const QRect &box)
{
    const int padX = std::max(6, box.width());
    const int padY = std::max(4, box.width() / 2);
    const QRect window = box.adjusted(-padX, -padY, padX, padY) & image.rect();
    if (window.isEmpty())
        return box & image.rect();

    const QImage crop = image.copy(window).convertToFormat(QImage::Format_Grayscale8);
    const int threshold = otsuThreshold(crop);
    const bool darkIsInk = darkPixelsAreInk(crop, threshold);

    QVector<int> ink(crop.width(), 0);
    for (int x = 0; x < crop.width(); ++x) {
        int count = 0;
        for (int y = 0; y < crop.height(); ++y) {
            const uchar *line = crop.constScanLine(y);
            const bool isInk = darkIsInk ? (line[x] < threshold) : (line[x] > threshold);
            if (isInk)
                ++count;
        }
        ink[x] = count;
    }

    // Tramo de tinta más cercano al centro de la caja. Con dos columnas dentro
    // de la ventana se queda con la del centro, no con la union de las dos.
    // Un hueco de 1-2 columnas con algo de tinta en cada una (la raya fina de
    // un glifo, como en «いけ、») no separa dos columnas: se une antes de elegir
    // el tramo. Un pasillo blanco de verdad sí las separa.
    std::vector<std::pair<int, int>> runs;
    for (int x = 0; x < crop.width();) {
        if (ink.at(x) < 2) {
            ++x;
            continue;
        }
        const int start = x;
        while (x < crop.width() && ink.at(x) >= 2)
            ++x;
        runs.emplace_back(start, x - 1);
    }
    for (std::size_t index = 0; index + 1 < runs.size();) {
        const int gapStart = runs[index].second + 1;
        const int gapEnd = runs[index + 1].first - 1;
        const int gap = gapEnd - gapStart + 1;
        const int mergedWidth = runs[index + 1].second - runs[index].first + 1;
        // Solo se une si el tramo resultante cabe en la caja (con un margen
        // corto): dos columnas vecinas que se tocan no se funden.
        bool join = gap >= 1 && gap <= 2 && mergedWidth <= box.width() + 2;
        for (int x = gapStart; join && x <= gapEnd; ++x) {
            if (ink.at(x) < 1)
                join = false;
        }
        if (join) {
            runs[index].second = runs[index + 1].second;
            runs.erase(runs.begin() + static_cast<std::ptrdiff_t>(index + 1));
        } else {
            ++index;
        }
    }
    const int center = std::clamp(box.center().x() - window.left(), 0, crop.width() - 1);
    int bestStart = -1;
    int bestEnd = -1;
    int bestDistance = crop.width() + 1;
    for (const auto &run : runs) {
        const int start = run.first;
        const int end = run.second;
        const int distance = center < start ? start - center : (center > end ? center - end : 0);
        if (distance < bestDistance) {
            bestDistance = distance;
            bestStart = start;
            bestEnd = end;
        }
    }
    if (bestStart < 0)
        return window;

    // Cuando dos columnas se tocan, el tramo de tinta las une y el recorte lee
    // las dos mezcladas. El alto de los glifos da el ancho de una columna: si
    // el tramo es más ancho, se queda solo con el trozo que cae bajo el centro
    // de la caja.
    const int margin = std::max(2, (bestEnd - bestStart + 1) / 10);
    const int left = std::max(0, bestStart - margin);
    const int width = std::min(crop.width() - left, bestEnd - bestStart + 1 + 2 * margin);
    return QRect(window.left() + left, window.top(), width, window.height());
}

/// Separa las columnas que caben dentro de una caja ancha. Con el texto muy
/// junto la tinta de dos columnas se toca, pero en el borde queda un valle más
/// claro. Se corta por esos valles y se descartan los cortes más estrechos que
/// un glifo (el paso vertical da el tamaño del glifo).
QVector<QRect> splitColumns(const QImage &image, const QRect &box)
{
    QVector<QRect> pieces{box};
    if (box.width() < 24 || box.height() < 40)
        return pieces;

    const QImage crop = image.copy(box).convertToFormat(QImage::Format_Grayscale8);
    if (crop.isNull())
        return pieces;
    const int threshold = otsuThreshold(crop);
    const bool darkIsInk = darkPixelsAreInk(crop, threshold);

    QVector<int> columnInk(crop.width(), 0);
    QVector<int> rowInk(crop.height(), 0);
    for (int y = 0; y < crop.height(); ++y) {
        const uchar *line = crop.constScanLine(y);
        for (int x = 0; x < crop.width(); ++x) {
            const bool isInk = darkIsInk ? (line[x] < threshold) : (line[x] > threshold);
            if (!isInk)
                continue;
            ++columnInk[x];
            ++rowInk[y];
        }
    }

    // Paso vertical: separación mediana entre los huecos de la columna.
    QVector<int> gapCenters;
    int blankStart = -1;
    for (int y = 0; y < crop.height(); ++y) {
        if (rowInk.at(y) < 2) {
            if (blankStart < 0)
                blankStart = y;
        } else if (blankStart >= 0) {
            gapCenters.append((blankStart + y - 1) / 2);
            blankStart = -1;
        }
    }
    double pitch = crop.width();
    if (gapCenters.size() >= 2) {
        QVector<int> diffs;
        for (int i = 1; i < gapCenters.size(); ++i)
            diffs.append(gapCenters.at(i) - gapCenters.at(i - 1));
        std::sort(diffs.begin(), diffs.end());
        pitch = diffs.at(diffs.size() / 2);
    }
    if (pitch < 12.0)
        return pieces;
    const int minimumWidth = std::max(10, static_cast<int>(pitch * 0.55));

    int maximum = 0;
    for (const int value : columnInk)
        maximum = std::max(maximum, value);
    if (maximum <= 0)
        return pieces;
    const int valley = std::max(1, static_cast<int>(maximum * 0.15));

    QVector<QRect> found;
    int start = -1;
    for (int x = 0; x < crop.width(); ++x) {
        const bool ink = columnInk.at(x) > valley;
        if (ink && start < 0)
            start = x;
        if ((!ink || x == crop.width() - 1) && start >= 0) {
            const int end = ink ? x : x - 1;
            if (end - start + 1 >= minimumWidth)
                found.append(QRect(start, 0, end - start + 1, crop.height()));
            start = -1;
        }
    }
    if (found.size() < 2)
        return pieces;

    pieces.clear();
    for (const QRect &piece : found) {
        const int margin = std::max(2, piece.width() / 16);
        const int left = std::max(0, piece.left() - margin);
        const int right = std::min(crop.width() - 1, piece.right() + margin);
        pieces.append(QRect(box.left() + left, box.top(), right - left + 1, box.height()));
    }
    return pieces;
}

/// Columna vertical: la caja es claramente más alta que ancha y el recorte
/// tiene al menos dos bandas de tinta apiladas (glifos uno sobre otro). Un
/// rótulo horizontal ancho nunca cumple la primera condición.
bool looksVertical(const QImage &image, const QRect &box)
{
    if (box.height() < 40 || box.width() < 8)
        return false;
    if (box.height() < box.width() * 1.4)
        return false;

    const QImage crop = image.copy(box).convertToFormat(QImage::Format_Grayscale8);
    if (crop.isNull())
        return false;
    const int threshold = otsuThreshold(crop);
    const bool darkIsInk = darkPixelsAreInk(crop, threshold);

    int bands = 0;
    bool inside = false;
    int blankRun = 0;
    for (int y = 0; y < crop.height(); ++y) {
        const uchar *line = crop.constScanLine(y);
        int ink = 0;
        for (int x = 0; x < crop.width(); ++x) {
            const bool isInk = darkIsInk ? (line[x] < threshold) : (line[x] > threshold);
            if (isInk)
                ++ink;
        }
        if (ink >= 2) {
            blankRun = 0;
            if (!inside) {
                inside = true;
                if (++bands >= 2)
                    return true;
            }
        } else if (inside && ++blankRun >= 2) {
            inside = false;
        }
    }
    return false;
}

/// Polígono que sigue la inclinación de la línea. El detector devuelve el
/// ángulo de la mancha en coordenadas de imagen: negativo cuando el texto sube
/// hacia la derecha. El cuadrilátero se gira con ese mismo signo (QTransform
/// gira en sentido horario para ángulos positivos en pantalla).
QPolygonF tiltedPolygon(const QRectF &rect, double degrees)
{
    if (std::abs(degrees) < 1.0 || rect.isEmpty())
        return rectToPolygon(rect);
    QTransform transform;
    transform.translate(rect.center().x(), rect.center().y());
    transform.rotate(degrees);
    transform.translate(-rect.center().x(), -rect.center().y());
    // Cuatro esquinas, no el rectángulo cerrado de cinco puntos: el bloque va
    // girado y cada esquina sigue la inclinación de la línea.
    QPolygonF quad;
    quad << transform.map(rect.topLeft()) << transform.map(rect.topRight())
         << transform.map(rect.bottomRight()) << transform.map(rect.bottomLeft());
    return quad;
}

/// Cuadrilátero ajustado a la tinta de una línea ladeada. La caja del
/// detector es axis-aligned y, con inclinación, es mucho más alta que la
/// línea y pisa las vecinas. Se recorta una franja paralela al texto, se
/// endereza, se ajusta a sus filas de tinta y se devuelve el cuadrilátero en
/// coordenadas de la imagen. Devuelve vacío si no hay una lectura fiable.
QPolygonF fittedLineQuad(const QImage &image, const QRectF &box, double degrees,
                         QRectF *bounds)
{
    if (std::abs(degrees) < 1.0 || box.isEmpty())
        return QPolygonF();
    const double radians = degrees * M_PI / 180.0;
    const double c = std::abs(std::cos(radians));
    const double s = std::abs(std::sin(radians));
    const double det = c * c - s * s;
    double length = 0.0;
    double thickness = 0.0;
    if (det > 0.15) {
        length = (box.width() * c - box.height() * s) / det;
        thickness = (box.height() * c - box.width() * s) / det;
    }
    if (length < 8.0 || thickness < 4.0) {
        length = std::max(box.width(), box.height());
        thickness = std::min(box.width(), box.height());
    }
    // La caja del detector es una banda fina (cerca de la mitad de la letra) y,
    // en una línea ladeada, su alto mezcla el giro con el grosor: deshacer el
    // giro con esa caja daba una franja más fina que la letra y recortaba el
    // trazo por arriba, abajo y en los extremos. La franja se pide generosa y
    // textCropRect se queda con la banda de tinta que contiene el centro.
    const double marginX = std::clamp(box.height() * 0.6, 8.0, 160.0);
    const double marginY = std::clamp(box.height() * 0.6, 8.0, 120.0);
    const double stripLength = std::max(16.0, std::max(length, box.width()) + 2.0 * marginX);
    const double stripThickness =
        std::max({16.0, thickness + 2.0 * marginY, box.height() * 2.0 + 2.0 * marginY});
    const QPolygonF strip =
        et::orientedQuad(box.center(), stripLength, stripThickness, degrees);
    QImage turned = et::cropBlockRegion(image, box, strip, 0);
    if (turned.isNull())
        return QPolygonF();
    const QRect trimmed = textCropRect(turned, turned.rect());
    if (trimmed.width() < 4 || trimmed.height() < 4)
        return QPolygonF();
    const et::OrientedBox frame{box.center(), double(turned.width()),
                                double(turned.height()), degrees};
    const QTransform back = et::deskewedToImageTransform(turned, frame);
    QPolygonF quad;
    quad << back.map(QPointF(trimmed.topLeft()))
         << back.map(QPointF(trimmed.topRight()))
         << back.map(QPointF(trimmed.bottomRight()))
         << back.map(QPointF(trimmed.bottomLeft()));
    if (bounds)
        *bounds = quad.boundingRect().intersected(QRectF(image.rect()));
    return quad;
}

/// Gira un recorte rellenando el fondo con blanco. Qt deja negras las
/// esquinas que el giro no cubre, y el reconocedor las toma por tinta.
QImage rotateOnWhite(const QImage &source, double degrees)
{
    const QImage turned =
        source.transformed(QTransform().rotate(degrees), Qt::SmoothTransformation);
    if (turned.isNull())
        return turned;
    QImage canvas(turned.size(), QImage::Format_RGB32);
    canvas.fill(Qt::white);
    QPainter painter(&canvas);
    painter.drawImage(0, 0, turned);
    painter.end();
    return canvas;
}

int editDistance(const QString &a, const QString &b)
{
    const int rows = a.size() + 1;
    const int columns = b.size() + 1;
    QVector<int> previous(columns);
    QVector<int> current(columns);
    for (int j = 0; j < columns; ++j)
        previous[j] = j;
    for (int i = 1; i < rows; ++i) {
        current[0] = i;
        for (int j = 1; j < columns; ++j) {
            const int cost = a.at(i - 1) == b.at(j - 1) ? 0 : 1;
            current[j] = std::min({previous[j] + 1, current[j - 1] + 1, previous[j - 1] + cost});
        }
        previous = current;
    }
    return previous.last();
}

/// Parte las columnas con tinta en palabras separadas por huecos anchos.
/// Medido en las muestras: el hueco de letra ronda 0,15 de la altura de tinta
/// y el de palabra 0,3-0,5. Por debajo de 0,28 no se separa, para no partir
/// palabras con letra espaciada.
QVector<WordSegment> wordsFromColumns(const std::vector<int> &columnInk, int firstInk,
                                      int lastInk, int inkHeight)
{
    QVector<WordSegment> segments;
    if (firstInk < 0 || lastInk - firstInk < 8 || inkHeight < 2)
        return segments;
    const int minimumWordGap = std::max(2, static_cast<int>(std::lround(inkHeight * 0.28)));
    int segmentStart = firstInk;
    int x = firstInk;
    while (x <= lastInk) {
        if (columnInk[static_cast<size_t>(x)] > 0) {
            ++x;
            continue;
        }
        int gapStart = x;
        while (x <= lastInk && columnInk[static_cast<size_t>(x)] == 0)
            ++x;
        const int gapWidth = x - gapStart;
        if (gapWidth < minimumWordGap)
            continue;

        WordSegment segment;
        segment.left = segmentStart;
        segment.right = gapStart - 1;
        if (segment.right - segment.left >= 4)
            segments.append(segment);
        segmentStart = x;
    }

    WordSegment last;
    last.left = segmentStart;
    last.right = lastInk;
    if (last.right - last.left >= 4)
        segments.append(last);
    return segments;
}

QVector<WordSegment> splitWords(const QImage &crop)
{
    QVector<WordSegment> segments;
    if (crop.isNull() || crop.width() < 8 || crop.height() < 8)
        return segments;

    const int width = crop.width();
    const int height = crop.height();

    const QImage gray = crop.convertToFormat(QImage::Format_Grayscale8);
    const int threshold = otsuThreshold(gray);
    const bool darkIsInk = darkPixelsAreInk(gray, threshold);

    std::vector<int> columnInk(static_cast<size_t>(width), 0);
    int inkTop = height;
    int inkBottom = -1;
    for (int y = 0; y < height; ++y) {
        const uchar *line = gray.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            const bool ink = darkIsInk ? (line[x] < threshold) : (line[x] > threshold);
            if (ink) {
                ++columnInk[static_cast<size_t>(x)];
                inkTop = std::min(inkTop, y);
                inkBottom = std::max(inkBottom, y);
            }
        }
    }
    int firstInk = -1;
    int lastInk = -1;
    for (int x = 0; x < width; ++x) {
        if (columnInk[static_cast<size_t>(x)] > 0) {
            if (firstInk < 0)
                firstInk = x;
            lastInk = x;
        }
    }
    if (inkBottom >= inkTop) {
        segments = wordsFromColumns(columnInk, firstInk, lastInk, inkBottom - inkTop + 1);
        if (segments.size() >= 2)
            return segments;
    }

    // Rótulo con relleno de color y contorno negro sobre fondo claro: el gris
    // mezcla el fondo con la tinta y Otsu deja columnas llenas en todas partes.
    // El relleno (saturado) sí separa palabras: se usa como segunda máscara.
    const QImage rgb = crop.convertToFormat(QImage::Format_RGB32);
    if (rgb.isNull())
        return segments;
    std::vector<int> colorColumns(static_cast<size_t>(width), 0);
    int colorTop = height;
    int colorBottom = -1;
    int colored = 0;
    // Relleno de color de verdad: píxeles saturados en tramos horizontales de
    // al menos 3. El texto negro con suavizado subpíxel (ClearType) deja
    // flecos de color de 1 px que, contados sueltos, parecían relleno y
    // partían palabras normales («WORL D»).
    for (int y = 0; y < height; ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        const auto saturated = [line](int x) {
            const QRgb pixel = line[x];
            const int high = std::max({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            const int low = std::min({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            return high - low >= 60 && high >= 100;
        };
        int x = 0;
        while (x < width) {
            if (!saturated(x)) {
                ++x;
                continue;
            }
            const int start = x;
            while (x < width && saturated(x))
                ++x;
            if (x - start < 3)
                continue;
            for (int k = start; k < x; ++k)
                ++colorColumns[static_cast<size_t>(k)];
            colorTop = std::min(colorTop, y);
            colorBottom = std::max(colorBottom, y);
            colored += x - start;
        }
    }
    const qint64 total = static_cast<qint64>(width) * height;
    if (colorBottom >= colorTop && colored * 100 >= total * 2 && colored * 100 <= total * 60) {
        int colorFirst = -1;
        int colorLast = -1;
        for (int x = 0; x < width; ++x) {
            if (colorColumns[static_cast<size_t>(x)] > 0) {
                if (colorFirst < 0)
                    colorFirst = x;
                colorLast = x;
            }
        }
        const QVector<WordSegment> byColor =
            wordsFromColumns(colorColumns, colorFirst, colorLast, colorBottom - colorTop + 1);
        if (byColor.size() >= 2)
            return byColor;
    }
    return segments;
}

} // namespace

OnnxOcrPlugin::OnnxOcrPlugin()
{
    const QString directory = QCoreApplication::applicationDirPath() + QStringLiteral("/models");
    bool hasCjk = false;
    const QString cjkDict = directory + QStringLiteral("/ppocrv5_dict.txt");
    // Modelo CJK de PP-OCRv5: chino, japonés (kana y kanji) y texto girado.
    // Su exportación no lleva el diccionario en los metadatos, así que se
    // carga aparte. Sin él queda el chino de PP-OCRv4, que no tiene kana.
    const QString cjkModel = directory + QStringLiteral("/cjk_rec.onnx");
    if (QFile::exists(cjkModel) && QFile::exists(cjkDict)) {
        m_recognizer.setPaths(QString(), cjkModel, cjkDict);
        hasCjk = true;
    } else {
        m_recognizer.setPaths(QString(), directory + QStringLiteral("/rec.onnx"), QString());
        hasCjk = QFile::exists(directory + QStringLiteral("/rec.onnx"));
    }

    const QString legacyModel = directory + QStringLiteral("/rec.onnx");
    const QString legacyDict = directory + QStringLiteral("/ppocr_keys_v1.txt");
    if (hasCjk && QFile::exists(legacyModel) && QFile::exists(legacyDict)
        && QFile::exists(cjkModel)) {
        m_legacyRecognizer.setPaths(QString(), legacyModel, legacyDict);
        m_hasLegacy = true;
    }

    // Los modelos de PP-OCRv5 leen su diccionario de los metadatos del ONNX.
    m_latinRecognizer.setPaths(QString(), directory + QStringLiteral("/latin_rec.onnx"),
                               QString());
    m_englishRecognizer.setPaths(QString(), directory + QStringLiteral("/en_rec.onnx"),
                                 QString());

    // Coreano y ruso llevan modelo propio: el diccionario CJK no tiene hangul
    // y el latino no tiene cirílico. Si el archivo no está, el idioma no se
    // ofrece: así el instalador puede decidir qué copiar.
    const QString koreanModel = directory + QStringLiteral("/korean_rec.onnx");
    if (QFile::exists(koreanModel)) {
        m_koreanRecognizer.setPaths(QString(), koreanModel,
                                    directory + QStringLiteral("/ppocrv5_korean_dict.txt"));
        m_hasKorean = true;
    }
    const QString eslavModel = directory + QStringLiteral("/eslav_rec.onnx");
    if (QFile::exists(eslavModel)) {
        m_russianRecognizer.setPaths(QString(), eslavModel,
                                     directory + QStringLiteral("/ppocrv5_eslav_dict.txt"));
        m_hasRussian = true;
    }

    m_languages << QStringLiteral("auto") << QStringLiteral("en");
    if (QFile::exists(directory + QStringLiteral("/latin_rec.onnx")))
        m_languages << QStringLiteral("es");
    if (hasCjk) {
        m_languages << QStringLiteral("ja") << QStringLiteral("zh");
    }
    if (m_hasKorean)
        m_languages << QStringLiteral("ko");
    if (m_hasRussian)
        m_languages << QStringLiteral("ru");
}

OnnxOcrPlugin::LineReading OnnxOcrPlugin::readLine(const QImage &crop, const QString &language)
{

    // Coreano y ruso usan su propio modelo: el CJK no tiene hangul ni cirílico.
    const bool korean = language.startsWith(QLatin1String("ko"));
    const bool russian = language.startsWith(QLatin1String("ru"));
    if (korean || russian) {
        RecEngine &engine = korean ? m_koreanRecognizer : m_russianRecognizer;
        LineReading scriptReading;
        scriptReading.recognition = engine.recognize(crop);
        scriptReading.engine = &engine;
        // Texto apretado: a más altura de entrada el modelo separa los glifos.
        if (scriptReading.recognition.ok && scriptReading.recognition.confidence < 0.75) {
            const Recognition retry = engine.recognize(crop, 64);
            if (retry.ok && !retry.text.trimmed().isEmpty()
                && retry.confidence > scriptReading.recognition.confidence + 0.02) {
                scriptReading.recognition = retry;
                scriptReading.height = 64;
            }
        }
        // Coreano: lecturas alternativas del CTC con el léxico de palabras
        // frecuentes. Corrige confusiones entre sílabas parecidas (는/놈) si
        // la lectura alternativa se segmenta mejor en palabras reales.
        if (korean && scriptReading.recognition.ok
            && scriptReading.recognition.confidence < 0.97
            && containsHangul(scriptReading.recognition.text)) {
            const QHash<QString, double> &lex = lexiconWords(QStringLiteral("ko"));
            if (!lex.isEmpty()) {
                const QString baseText = scriptReading.recognition.text.trimmed();
                auto hangulOnly = [](const QString &value) {
                    QString letters;
                    for (const QChar ch : value) {
                        if (ch.isLetterOrNumber())
                            letters.append(ch);
                    }
                    return letters;
                };
                const QString baseLetters = hangulOnly(baseText);
                const double baseCoverage = lexiconCoverage(baseText, lex);
                double bestCoverage = baseCoverage;
                const Recognition *chosen = nullptr;
                const QVector<Recognition> alts =
                    m_koreanRecognizer.recognizeAlternatives(crop, 48, 4);
                for (int a = 1; a < alts.size(); ++a) {
                    const Recognition &alt = alts.at(a);
                    const QString altText = alt.text.trimmed();
                    if (!alt.ok || altText.isEmpty() || !containsHangul(altText))
                        continue;
                    const QString altLetters = hangulOnly(altText);
                    if (altLetters.size() < baseLetters.size())
                        continue;
                    const double altCoverage = lexiconCoverage(altText, lex);
                    if (altCoverage > bestCoverage + 0.15
                        && alt.confidence >= 0.6 * scriptReading.recognition.confidence) {
                        bestCoverage = altCoverage;
                        chosen = &alts.at(a);
                    }
                }
                if (qEnvironmentVariableIsSet("ET_OCR_DEBUG"))
                    fprintf(stderr, "OCRLexKo [%s] cov=%.2f alts=%d\n",
                            qUtf8Printable(baseText), baseCoverage,
                            static_cast<int>(alts.size()));
                if (chosen)
                    scriptReading.recognition = *chosen;
            }
        }
        // Una página coreana o rusa también lleva rótulos en inglés: si la
        // lectura no trae la escritura pedida, se compara con el modelo base.
        const QString scriptText = scriptReading.recognition.text;
        const bool scriptFound = korean ? containsHangul(scriptText) : containsCyrillic(scriptText);
        if (!scriptFound && scriptReading.recognition.confidence < 0.8) {
            LineReading base;
            base.recognition = m_recognizer.recognize(crop);
            base.engine = &m_recognizer;
            if (base.recognition.ok
                && base.recognition.confidence > scriptReading.recognition.confidence + 0.03) {
                base.recognition.text = normalizeScriptPunctuation(base.recognition.text);
                return base;
            }
        }
        scriptReading.recognition.text = normalizeScriptPunctuation(scriptReading.recognition.text);
        return scriptReading;
    }

    LineReading reading;
    reading.recognition = m_recognizer.recognize(crop);
    reading.engine = &m_recognizer;
    // Lectura del modelo base. El rótulo suele ir en mayúsculas: si el modelo
    // especializado solo cambia la caja de una o dos letras, se recupera la
    // caja alta pero se conservan los espacios y comillas de la especializada.
    const QString baseText = reading.recognition.text;

    const bool asian = language.startsWith(QLatin1String("zh"))
                       || language.startsWith(QLatin1String("ja"));

    // En modo automático la columna vertical también se lee con el modelo CJK,
    // así que el margen se aplica a cualquier lectura que traiga esa escritura.
    if (asian || containsCjk(reading.recognition.text)) {
        // El recorte llega pegado a la tinta y el primer y el último glifo
        // quedan cortados: 一 sale como よ y ？ como ：. Con papel alrededor el
        // modelo los ve enteros. Se queda esa lectura si no pierde glifos ni
        // baja mucho la media (las columnas de una captura son pequeñas y la
        // media sola no distingue un signo de otro).
        const Recognition spaced = m_recognizer.recognize(withWhiteMargin(crop, 0.12));
        const QString spacedText = spaced.text.trimmed();
        // Solo se cambia la lectura si la nueva no es la misma letra a letra y
        // sigue teniendo todos los glifos: así el margen corrige el glifo
        // cortado sin convertir un signo en otro.
        const bool sameLetters =
            compactUpper(spacedText) == compactUpper(reading.recognition.text);
        // El margen blanco no puede cambiar hangul por un carácter chino
        // parecido: eso convertía «미오» en «叫». Si la lectura ya trae hangul,
        // la nueva tiene que traerlo también.
        const bool keepsHangul = !containsHangul(reading.recognition.text)
            || containsHangul(spacedText);
        if (spaced.ok && !spacedText.isEmpty() && !sameLetters && keepsHangul
            && countCjkChars(spacedText) >= countCjkChars(reading.recognition.text)
            && spaced.confidence >= reading.recognition.confidence - 0.06) {
            reading.recognition = spaced;
            reading.height = 48;
        }

        if (qEnvironmentVariableIsSet("ET_OCR_DEBUG") && reading.recognition.ok
            && containsCjk(reading.recognition.text)
            && reading.recognition.confidence < 1.01) {
            const QVector<Recognition> alts =
                m_recognizer.recognizeAlternatives(crop, 48, 4);
            for (int a = 1; a < alts.size(); ++a)
                fprintf(stderr, "OCRALTT [%s] %.2f base=[%s]\n",
                        qUtf8Printable(alts.at(a).text), alts.at(a).confidence,
                        qUtf8Printable(reading.recognition.text));
        }
        // Segunda opinión con el modelo chino PP-OCRv4 (rec.onnx), otra red ya
        // presente en models/ entrenada con otros datos. Solo se acepta en
        // líneas sin kana, si no pierde glifos ni signos y sube con holgura.
        if (m_hasLegacy && !qEnvironmentVariableIsSet("ET_OCR_NO_LEGACY")
            && reading.recognition.ok && containsCjk(reading.recognition.text)) {
            const QString currentText = reading.recognition.text;
            bool currentHasKana = false;
            for (const QChar ch : currentText) {
                const ushort u = ch.unicode();
                if ((u >= 0x3040 && u <= 0x30FF) || (u >= 0xFF66 && u <= 0xFF9F))
                    currentHasKana = true;
            }
            if (!currentHasKana) {
                const Recognition legacy = m_legacyRecognizer.recognize(crop);
                const QString legacyText = legacy.text.trimmed();
                if (legacy.ok && !legacyText.isEmpty() && containsCjk(legacyText)
                    && countCjkChars(legacyText) >= countCjkChars(currentText)
                    && punctuationKeptCount(legacyText)
                           >= punctuationKeptCount(currentText)
                    && legacy.confidence > reading.recognition.confidence + 0.05) {
                    // El modelo legacy es chino y a veces devuelve formas
                    // simplificadas en líneas japonesas (無視 -> 無视): el
                    // léxico veta el cambio si la cobertura baja.
                    const double legacyCov = std::max(
                        lexiconCoverage(legacyText, lexiconWords(QStringLiteral("zh"))),
                        lexiconCoverage(legacyText, lexiconWords(QStringLiteral("ja"))));
                    const double currentCov = std::max(
                        lexiconCoverage(currentText, lexiconWords(QStringLiteral("zh"))),
                        lexiconCoverage(currentText, lexiconWords(QStringLiteral("ja"))));
                    if (currentCov < 0.0 || legacyCov + 0.02 >= currentCov) {
                        reading.recognition = legacy;
                        reading.engine = &m_legacyRecognizer;
                        reading.height = 48;
                    }
                }
            }
        }

        // Lecturas alternativas del CTC con el léxico de palabras frecuentes:
        // el modelo a veces duda entre un carácter común y otro raro (何/可) o
        // pierde un signo final (！ por 。). Se generan hasta tres lecturas más
        // y se elige la que mejor se segmenta en palabras del léxico, o la que
        // conserva el punto final si las letras son las mismas.
        if (reading.recognition.ok && !containsHangul(reading.recognition.text)) {
            const QString baseReading = reading.recognition.text.trimmed();
            bool hasKana = false;
            for (const QChar ch : baseReading) {
                const ushort u = ch.unicode();
                if ((u >= 0x3040 && u <= 0x30FF) || (u >= 0xFF66 && u <= 0xFF9F))
                    hasKana = true;
            }
            const QString lexName = hasKana ? QStringLiteral("ja")
                : (language.startsWith(QLatin1String("ja")) ? QStringLiteral("ja")
                                                             : QStringLiteral("zh"));
            const QHash<QString, double> &lex = lexiconWords(lexName);
            // En modo automático y sin kana no se sabe si el texto es chino o
            // japonés: se prueba también el léxico japonés y se toma el mejor.
            const bool dualLexicon = language.startsWith(QLatin1String("auto"));
            const QHash<QString, double> &lexJa = lexiconWords(QStringLiteral("ja"));
            const QHash<QString, double> &lexZh = lexiconWords(QStringLiteral("zh"));
            const auto coverageOf = [&](const QString &value) {
                const double primary = lexiconCoverage(value, lex);
                if (!dualLexicon)
                    return primary;
                return std::max(primary, std::max(lexiconCoverage(value, lexJa),
                                                lexiconCoverage(value, lexZh)));
            };
            const QVector<Recognition> alts =
                m_recognizer.recognizeAlternatives(crop, 48, 4);
            if (alts.size() > 1) {
                auto lettersOf = [](const QString &value) {
                    QString letters;
                    for (const QChar ch : value) {
                        if (ch.isLetterOrNumber())
                            letters.append(ch);
                    }
                    return letters;
                };
                const QString baseLetters = lettersOf(baseReading);
                const double baseCoverage = coverageOf(baseReading);
                double bestCoverage = baseCoverage;
                const Recognition *chosen = nullptr;
                const Recognition *punctChosen = nullptr;
                const Recognition *vowelChosen = nullptr;
                const auto longVowelCount = [](const QString &value) {
                    return value.count(QChar(0x30FC));
                };
                const bool baseHasPauseMark = baseReading.contains(QChar(0xFF1A))
                    || baseReading.contains(QChar(0xFF0C));
                for (int a = 1; a < alts.size(); ++a) {
                    const Recognition &alt = alts.at(a);
                    const QString altText = alt.text.trimmed();
                    if (!alt.ok || altText.isEmpty())
                        continue;
                    const QString altLetters = lettersOf(altText);
                    const bool sameLetters = altLetters == baseLetters;
                    if (sameLetters && altText.size() > 0 && baseReading.size() > 0) {
                        // Mismo texto con otro signo final o pausa: se prefiere
                        // «。» sobre «！» y «…» sobre «：»/«，».
                        const bool dotFinal = altText.endsWith(QChar(0x3002))
                            && (baseReading.endsWith(QChar(0xFF01))
                                || baseReading.endsWith(QLatin1Char('!')));
                        const bool ellipsis = altText.contains(QChar(0x2026))
                            && !baseReading.contains(QChar(0x2026))
                            && (baseHasPauseMark || baseReading.contains(QChar(0xFF1F)));
                        if (dotFinal || ellipsis) {
                            if (!punctChosen || alt.confidence > punctChosen->confidence)
                                punctChosen = &alts.at(a);
                            continue;
                        }
                    }
                    // Vocal larga: el modelo pierde la raya en katakana
                    // (マリニエル -> マリニエール). Se prefiere la lectura con «ー».
                    if (longVowelCount(altText) > longVowelCount(baseReading)
                        && altLetters.size() >= baseLetters.size()
                        && alt.confidence >= 0.6 * reading.recognition.confidence) {
                        if (!vowelChosen || alt.confidence > vowelChosen->confidence)
                            vowelChosen = &alts.at(a);
                        continue;
                    }
                    if (baseCoverage < 0.0 || altLetters.size() < baseLetters.size()
                        || sameLetters)
                        continue;
                    // Solo se cambia por el léxico una lectura dudosa: una
                    // lectura segura (吃完这根胡萝卜) no se toca aunque una
                    // alternativa rara tenga más palabras comunes.
                    if (reading.recognition.confidence >= 0.90)
                        continue;
                    const double altCoverage = coverageOf(altText);
                    if (altCoverage > bestCoverage + 0.08
                        && alt.confidence >= 0.55 * reading.recognition.confidence) {
                        bestCoverage = altCoverage;
                        chosen = &alts.at(a);
                    }
                }
                if (qEnvironmentVariableIsSet("ET_OCR_DEBUG"))
                    fprintf(stderr, "OCRLex [%s] cov=%.2f alts=%d\n",
                            qUtf8Printable(baseReading), baseCoverage,
                            static_cast<int>(alts.size()));
                if (punctChosen) {
                    reading.recognition = *punctChosen;
                    reading.height = 48;
                } else if (vowelChosen) {
                    reading.recognition = *vowelChosen;
                    reading.height = 48;
                } else if (chosen) {
                    reading.recognition = *chosen;
                    reading.height = 48;
                }
            }
        }

        // Pausa escrita con puntos: el modelo la sustituye por «：», «？», «，»
        // o «8» aunque «…» esté en su diccionario. La regla mira la tinta: los
        // puntos seguidos, o un signo poco seguro sobre un hueco ancho. Si la
        // evidencia aparece, el hueco pasa a «……».
        if (reading.recognition.ok && !reading.recognition.text.contains(QChar(0x2026))
            && !reading.recognition.text.contains(QStringLiteral("..."))) {
            QString text = reading.recognition.text;
            int position = -1;
            int count = 0;
            for (int index = 0; index < text.size(); ++index) {
                if (!et::isPauseSubstitute(text.at(index)))
                    continue;
                position = index;
                ++count;
            }
            // Solo si el hueco es uno y no está en los extremos: un signo de
            // más al principio (una mancha de la columna vecina) no es la pausa.
            if (count == 1 && position > 0 && position < text.size() - 1) {
                const InkRuns ink = inkColumnRuns(crop);
                PauseSignEvidence evidence;
                evidence.sign = text.at(position);
                const QVector<double> &confidences = reading.recognition.charConfidences;
                evidence.confidence = confidences.value(position, reading.recognition.confidence);
                const double left = confidences.value(position - 1, evidence.confidence);
                const double right = confidences.value(position + 1, evidence.confidence);
                evidence.neighbourConfidence = std::min(left, right);
                evidence.letterWidth = ink.medianWidth;
                evidence.inkWidth = pauseCellWidth(ink, crop.width(), position, text.size());
                // Signo estrecho de la misma línea: el más fino por debajo de
                // media letra. Si no hay, se estima a un tercio de la letra.
                for (const int width : ink.widths) {
                    if (width * 10 <= ink.medianWidth * 6
                        && (evidence.colonWidth == 0 || width < evidence.colonWidth))
                        evidence.colonWidth = width;
                }
                // Con un solo tramo la medida no separa signo de línea: la tinta
                // de toda la columna es un bloque y no hay celda que medir.
                const bool measurable = ink.runs.size() >= 4;
                if (hasPauseDotRun(ink)
                    || (measurable && et::pauseReadsAsEllipsis(evidence))) {
                    text.replace(position, 1, QStringLiteral("……"));
                    reading.recognition.text = text;
                }
            }
        }
        // Una lectura CJK floja a 48 px suele fallar en letras finas o muy
        // juntas ("て" por "で", un kana por un kanji). A más altura de entrada
        // el modelo separa los trazos. Solo se acepta si trae CJK, no pierde
        // glifos y sube la confianza con holgura.
        if (reading.recognition.ok
            && (containsCjk(reading.recognition.text)
                || reading.recognition.confidence < 0.5)) {
            const int baseCjk = countCjkChars(reading.recognition.text);
            const int baseLetters = countLetters(reading.recognition.text);
            const auto tryCjk = [&](const QImage &source, int height) {
                const Recognition retry = m_recognizer.recognize(source, height);
                const QString retryText = retry.text.trimmed();
                if (qEnvironmentVariableIsSet("ET_OCR_DEBUG"))
                    fprintf(stderr, "OCRCJK %d h=%d [%s] %.2f base=[%s] %.2f\n", height,
                            source.width(), qUtf8Printable(retryText), retry.confidence,
                            qUtf8Printable(reading.recognition.text),
                            reading.recognition.confidence);
                if (!retry.ok || retryText.isEmpty() || containsHangul(retryText))
                    return;
                if (compactUpper(retryText) == compactUpper(reading.recognition.text))
                    return;
                const int retryCjk = countCjkChars(retryText);
                const int retryLetters = countLetters(retryText);
                const bool hadEllipsis =
                    reading.recognition.text.contains(QChar(0x2026))
                    || reading.recognition.text.contains(QStringLiteral("..."));
                const bool hasEllipsis = retryText.contains(QChar(0x2026))
                    || retryText.contains(QStringLiteral("..."));
                const bool betterText = baseCjk == 0
                    ? retryCjk > 0
                    : (retryCjk >= baseCjk && retryLetters >= baseLetters
                       && punctuationKeptCount(retryText)
                              >= punctuationKeptCount(reading.recognition.text)
                       && (!hadEllipsis || hasEllipsis));
                if (betterText && retry.confidence > reading.recognition.confidence + 0.07) {
                    reading.recognition = retry;
                    reading.height = height;
                }
            };
            if (reading.recognition.confidence < 0.85) {
                tryCjk(crop, 64);
                tryCjk(crop, 72);
            }
            if (reading.recognition.confidence < 0.7)
                tryCjk(withWhiteMargin(crop, 0.15), 64);
        }
        // Sin return: una lectura CJK puede ser hangul mal leído y tiene que
        // llegar a la prueba del modelo coreano de más abajo.
    }

    // En automático una lectura base fallida no termina: el modelo chino no
    // tiene hangul ni cirílico, y una línea coreana o rusa puede llegar aquí
    // sin texto. Los modelos de escritura se prueban más abajo.
    const bool automatic = language.startsWith(QLatin1String("auto"));
    if (!reading.recognition.ok && !automatic)
        return reading;

    // Dos lecturas con las mismas letras solo pueden cambiar en los signos. La
    // media no sirve para elegir ahí (un punto y una coma puntúan igual), así
    // que se queda la que conserva más signos: un apóstrofo o un punto no se
    // pierden por una lectura vecina algo más optimista.
    // Se compara letra a letra y con la caja tal cual: un cambio de caja
    // (RIGHT NOw) no es un signo distinto y sí se puede corregir con la otra
    // lectura.
    auto lettersOnly = [](const QString &text) {
        QString letters;
        letters.reserve(text.size());
        for (const QChar character : text) {
            if (character.isLetterOrNumber())
                letters.append(character);
        }
        return letters;
    };
    // Solo cuenta como diferencia de signos si los signos cambian de verdad:
    // dos lecturas con las mismas letras y los mismos signos que solo difieren
    // en los espacios sí se comparan por confianza (una lee los espacios bien y
    // la otra no).
    auto signsOnly = [](const QString &text) {
        QString signs;
        for (const QChar character : text) {
            if (!character.isLetterOrNumber() && !character.isSpace())
                signs.append(character);
        }
        return signs;
    };
    auto onlyPunctuationDiffers = [&lettersOnly, &signsOnly](const QString &first,
                                                             const QString &second) {
        return first != second && lettersOnly(first) == lettersOnly(second)
               && signsOnly(first) != signsOnly(second);
    };
    auto punctuationKept = [](const QString &first, const QString &second) {
        return punctuationKeptCount(first) > punctuationKeptCount(second);
    };

    // Los modelos latino e inglés no tienen hangul: en una lectura CJK o
    // coreana solo estorban.
    if (reading.recognition.ok && !containsCjk(reading.recognition.text)) {
        QString latinError;
        if (m_latinRecognizer.ensureLoaded(&latinError)) {
            const Recognition latin = m_latinRecognizer.recognize(crop);
            const bool sameLetters = onlyPunctuationDiffers(latin.text, reading.recognition.text);
            // El modelo base chino pega palabras ("YOUGOING"); si el latino
            // trae las mismas letras y más espacios, se prefiere aunque su
            // confianza sea algo menor.
            const bool spaced = compactUpper(latin.text) == compactUpper(reading.recognition.text)
                && countSpaces(latin.text) > countSpaces(reading.recognition.text)
                && latin.confidence + 0.05 >= reading.recognition.confidence;
            const bool better = spaced || (sameLetters ? punctuationKept(latin.text, reading.recognition.text)
                                          : latin.confidence + 0.03 >= reading.recognition.confidence);
            if (latin.ok && !latin.text.trimmed().isEmpty() && better) {
                // El modelo latino está especializado; se prefiere salvo que el chino
                // dé una lectura claramente más segura.
                reading.recognition = latin;
                reading.engine = &m_latinRecognizer;
            }
        }

        // El modelo inglés separa mejor el apóstrofo de la I y usa comillas rectas,
        // pero no tiene acentos: solo se consulta si la lectura no los lleva.
        if (!hasNonAsciiLetters(reading.recognition.text)) {
            QString englishError;
            if (m_englishRecognizer.ensureLoaded(&englishError)) {
                const Recognition english = m_englishRecognizer.recognize(crop);
                const bool sameLetters =
                    onlyPunctuationDiffers(english.text, reading.recognition.text);
                const bool spaced =
                    compactUpper(english.text) == compactUpper(reading.recognition.text)
                    && countSpaces(english.text) > countSpaces(reading.recognition.text)
                    && english.confidence + 0.05 >= reading.recognition.confidence;
                const bool better =
                    spaced || (sameLetters ? punctuationKept(english.text, reading.recognition.text)
                                : english.confidence + 0.02 >= reading.recognition.confidence);
                if (english.ok && !english.text.trimmed().isEmpty()
                    && english.confidence >= kEnglishMinimumConfidence
                    && !hasNonAsciiLetters(english.text) && better) {
                    reading.recognition = english;
                    reading.engine = &m_englishRecognizer;
                }
            }
        }

        // El rótulo iba en mayúsculas y el modelo devolvió una o dos minúsculas
        // sueltas ("RIGHT NOw"). Si las letras son las mismas y no hay
        // comillas, se recupera la caja alta.
        if (reading.recognition.ok && !isAllUpper(reading.recognition.text)
            && isAllUpper(baseText) && countLowercase(reading.recognition.text) <= 2
            && !reading.recognition.text.contains(QLatin1Char('\''))
            && !reading.recognition.text.contains(QLatin1Char('"'))
            && compactUpper(reading.recognition.text) == compactUpper(baseText)) {
            reading.recognition.text = reading.recognition.text.toUpper();
        }
    }

    // Idioma automático: una lectura floja puede ser coreano o ruso mal leído,
    // porque el modelo base no tiene esas escrituras. Solo se acepta una
    // lectura que traiga la escritura del modelo que la produjo.
    if (language.startsWith(QLatin1String("auto"))) {
        const QString autoBaseText = reading.recognition.text;
        const bool baseHasDigits = countDigits(autoBaseText) > 0;
        // Una cifra suelta no puede ser hangul: si la lectura base trae
        // dígitos, se prueba el coreano aunque su confianza sea alta. Es el
        // caso de «미» leído como «4».
        // Una o dos letras CJK sueltas también son sospechosas: el modelo base
        // lee una sílaba hangul como un carácter chino parecido («미»→«叫»).
        const int baseCjk = countCjkChars(autoBaseText);
        const bool cjkLookalike = baseCjk > 0 && baseCjk <= 2
            && !containsHangul(autoBaseText) && countLetters(autoBaseText) == baseCjk;
        // Una caja ancha con una o dos letras no es una lectura completa: el
        // modelo base puede devolver "T." con 91 % sobre una línea rusa de 20
        // letras. La media de confianza no lo delata; la anchura sí.
        const int baseLetters = countLetters(autoBaseText);
        // Sin letras (solo un signo) también es una lectura incompleta: la base
        // devolvió "?" al 96 % sobre una línea rusa entera.
        const bool sparseReading = baseLetters <= 8
            && crop.width() * 2 > crop.height() * std::max(1, baseLetters) * 3;
        // Una línea cirílica leída como latín también es sospechosa, aunque la
        // media sea alta. El cirílico solo se acepta más abajo si de verdad
        // trae cirílico y no pierde letras, así que probarlo aquí es barato y
        // seguro.
        const bool latinBase = !containsCyrillic(autoBaseText) && !containsCjk(autoBaseText)
            && !containsHangul(autoBaseText);
        // Una lectura latina de una o tres letras puede ser cualquier cosa
        // ("왜??" salía como "LH??"): también se consulta la escritura propia.
        const bool suspicious = !reading.recognition.ok
            || reading.recognition.confidence < 0.9 || baseHasDigits || cjkLookalike
            || sparseReading || (latinBase && (baseLetters >= 5 || baseLetters <= 3));
        struct ScriptAttempt {
            RecEngine *engine = nullptr;
            bool (*detects)(const QString &) = nullptr;
            bool available = false;
        };
        const ScriptAttempt attempts[2] = {
            {&m_koreanRecognizer, &containsHangul, m_hasKorean},
            {&m_russianRecognizer, &containsCyrillic, m_hasRussian}};
        if (suspicious) {
            for (const ScriptAttempt &attempt : attempts) {
                if (!attempt.available)
                    continue;
                const Recognition candidate = attempt.engine->recognize(crop);
                const QString candidateText = candidate.text.trimmed();
                if (!candidate.ok || candidateText.isEmpty() || !attempt.detects(candidateText))
                    continue;
                const double best = reading.recognition.ok ? reading.recognition.confidence : 0.0;
                const bool koreanEngine = attempt.engine == &m_koreanRecognizer;
                // Una línea cirílica leída como latín puede salir con el 98 % de
                // confianza ("BCTPETMCAY MOCTA."): la media no la delata. Si la
                // base es latina, el candidato trae cirílico de verdad y no
                // pierde letras, se acepta con menos margen.
                const int candidateCyrillic = [&candidateText] {
                    int count = 0;
                    for (const QChar character : candidateText) {
                        const ushort code = character.unicode();
                        if (code >= 0x0400 && code <= 0x04FF)
                            ++count;
                    }
                    return count;
                }();
                const bool cyrillicSwap = !koreanEngine && !containsCyrillic(autoBaseText)
                    && !baseHasDigits && !containsCjk(autoBaseText)
                    && countLetters(autoBaseText) >= 5
                    && candidateCyrillic >= 5
                    && candidateCyrillic * 10 >= countLetters(candidateText) * 6;
                // Con cifras en la lectura base no puede haber hangul: se acepta
                // el coreano aunque su confianza no sea mayor. El coreano también
                // se acepta sin mejora clara, porque el modelo base no tiene
                // hangul. El cirílico exige mejora: una línea latina floja puede
                // parecer cirílica al modelo equivocado.
                double minimum = (koreanEngine || baseHasDigits || sparseReading)
                    ? best - 0.1 : (cyrillicSwap ? best - 0.03 : best + 0.05);
                // Un candidato con hangul de verdad frente a una lectura base
                // que no es hangul (signos sueltos, CJK parecido, latín de dos
                // letras): el modelo base no tiene hangul, así que su lectura no
                // compite aunque su media sea algo mayor. Solo se descarta si
                // el candidato es tan flojo que no parece texto.
                if (koreanEngine) {
                    const int candidateLetters = countLetters(candidateText);
                    const bool baseIsHangul = containsHangul(autoBaseText);
                    const bool baseDoubtful = !baseIsHangul
                        && (baseLetters <= 3 || containsCjk(autoBaseText) || baseHasDigits
                            || reading.recognition.confidence < 0.78);
                    if (baseDoubtful && candidateLetters > 0
                        && (candidateLetters > baseLetters || baseLetters <= 3)) {
                        minimum = std::min(minimum, std::min(best - 0.1, 0.5));
                    }
                }
                if (qEnvironmentVariableIsSet("ET_OCR_DEBUG"))
                    fprintf(stderr, "OCRAUTO base=[%s] %.2f cand=[%s] %.2f min=%.2f\n",
                            qUtf8Printable(autoBaseText), best, qUtf8Printable(candidateText),
                            candidate.confidence, minimum);
                if (candidate.confidence < minimum)
                    continue;
                reading.recognition = candidate;
                reading.engine = attempt.engine;
                // Texto apretado o con trazo fino: a más altura de entrada el
                // modelo separa mejor las letras. Como en el idioma coreano
                // pedido a mano, se prueba 64 y se queda si mejora.
                if (koreanEngine && reading.recognition.confidence < 0.75) {
                    const Recognition retry = attempt.engine->recognize(crop, 64);
                    if (retry.ok && !retry.text.trimmed().isEmpty()
                        && containsHangul(retry.text)
                        && retry.confidence > reading.recognition.confidence + 0.02) {
                        reading.recognition = retry;
                        reading.height = 64;
                    }
                }
                // Léxico coreano sobre lecturas alternativas del CTC: el modelo
                // confunde sílabas parecidas (는 por 놈). Se acepta otra lectura
                // si se segmenta mejor en palabras frecuentes.
                if (koreanEngine && reading.recognition.confidence < 0.97) {
                    const QHash<QString, double> &lexKo =
                        lexiconWords(QStringLiteral("ko"));
                    if (!lexKo.isEmpty()) {
                        const QString koBase = reading.recognition.text.trimmed();
                        const double koBaseCov = lexiconCoverage(koBase, lexKo);
                        const QVector<Recognition> koAlts =
                            m_koreanRecognizer.recognizeAlternatives(crop, 48, 4);
                        const Recognition *koChosen = nullptr;
                        double koBest = koBaseCov;
                        if (qEnvironmentVariableIsSet("ET_OCR_DEBUG")) {
                            for (int a = 1; a < koAlts.size(); ++a)
                                fprintf(stderr, "OCRALTTKo [%s] %.2f base=[%s]\n",
                                        qUtf8Printable(koAlts.at(a).text),
                                        koAlts.at(a).confidence, qUtf8Printable(koBase));
                        }
                        for (int a = 1; a < koAlts.size(); ++a) {
                            const Recognition &alt = koAlts.at(a);
                            const QString altText = alt.text.trimmed();
                            if (!alt.ok || altText.isEmpty() || !containsHangul(altText))
                                continue;
                            const double altCov = lexiconCoverage(altText, lexKo);
                            if (altCov > koBest + 0.10
                                && alt.confidence >= 0.55 * reading.recognition.confidence
                                && countLetters(altText) >= countLetters(koBase)) {
                                koBest = altCov;
                                koChosen = &koAlts.at(a);
                            }
                        }
                        if (qEnvironmentVariableIsSet("ET_OCR_DEBUG"))
                            fprintf(stderr, "OCRLexKo [%s] cov=%.2f alts=%d\n",
                                    qUtf8Printable(koBase), koBaseCov,
                                    static_cast<int>(koAlts.size()));
                        if (koChosen)
                            reading.recognition = *koChosen;
                    }
                }
            }
        }
    }

    // A otra escala de entrada el modelo suele separar la letra del dígito.
    // Nunca se aplica a una lectura con hangul o cirílico: ahí los dígitos son
    // letras y reintentar los convertiría en números.
    if (reading.recognition.ok && hasConfusableDigits(reading.recognition.text)
        && !containsHangul(reading.recognition.text)
        && !containsCyrillic(reading.recognition.text)) {
        // Se prueban dos escalas: la lectura correcta no siempre es la de mayor
        // altura. Se acepta solo una lectura sin dígitos y con confianza similar.
        for (const int height : {64, 72, 80}) {
            const Recognition retry = reading.engine->recognize(crop, height);
            if (!retry.ok || retry.text.trimmed().isEmpty() || countDigits(retry.text) != 0)
                continue;
            if (retry.confidence + 0.1 < reading.recognition.confidence)
                continue;
            reading.recognition = retry;
            reading.height = height;
            break;
        }
    }
    reading.recognition.text = normalizeScriptPunctuation(reading.recognition.text);
    reading.recognition.text = normalizeJapaneseOrthography(reading.recognition.text);
    // Un relleno de color o un trazo grueso convierte el punto chino «。» en
    // «！» para el modelo. Si la tinta del último trazo es una mota baja, es un
    // punto: se corrige sobre el recorte que de verdad produjo la lectura.
    if (containsCjk(reading.recognition.text) && !containsHangul(reading.recognition.text)
        && (reading.recognition.text.endsWith(QChar(0xFF01))
            || reading.recognition.text.endsWith(QLatin1Char('!')))
        && trailingInkIsSmallDot(crop))
        reading.recognition.text.back() = QChar(0x3002);
    return reading;
}

OnnxOcrPlugin::LineReading OnnxOcrPlugin::readEnhanced(const QImage &crop,
                                                       const QString &language,
                                                       const LineReading &direct)
{
    LineReading best = direct;
    if (crop.isNull() || crop.width() < 8 || crop.height() < 8)
        return best;
    // Binarizar cuesta poco y solo se hace cuando la lectura directa es floja.
    // Dos variantes: la normal (tinta oscura) y la invertida (rótulo claro
    // sobre fondo oscuro, que al invertir queda como tinta oscura).
    for (const bool invert : {false, true}) {
        QImage gray = crop.convertToFormat(QImage::Format_Grayscale8);
        if (gray.isNull())
            continue;
        if (invert)
            gray.invertPixels();
        const int threshold = otsuThreshold(gray);
        const bool darkIsInk = darkPixelsAreInk(gray, threshold);
        QImage binary(gray.size(), QImage::Format_Grayscale8);
        for (int y = 0; y < gray.height(); ++y) {
            const uchar *source = gray.constScanLine(y);
            uchar *target = binary.scanLine(y);
            for (int x = 0; x < gray.width(); ++x) {
                const bool isInk = darkIsInk ? (source[x] < threshold) : (source[x] > threshold);
                target[x] = isInk ? 0 : 255;
            }
        }
        const LineReading candidate = readLine(binary, language);
        const QString text = candidate.recognition.text.trimmed();
        if (!candidate.recognition.ok || text.isEmpty())
            continue;
        // Una lectura nueva tiene que ser claramente mejor y no perder letras.
        if (countLetters(text) < countLetters(best.recognition.text))
            continue;
        if (candidate.recognition.confidence < best.recognition.confidence + 0.08)
            continue;
        best = candidate;
    }

    const QImage light = lightFillBinary(crop);
    if (!light.isNull()) {
        const LineReading candidate = readLine(light, language);
        const QString text = candidate.recognition.text.trimmed();
        if (candidate.recognition.ok && !text.isEmpty()
            && countLetters(text) >= countLetters(best.recognition.text)) {
            const bool moreLetters =
                countLetters(text) > countLetters(best.recognition.text);
            const double margin = moreLetters ? -0.10 : 0.08;
            if (candidate.recognition.confidence >= best.recognition.confidence + margin
                || (best.recognition.confidence < 0.6
                    && candidate.recognition.confidence >= 0.6))
                best = candidate;
        }
    }
    // Tinta de color sobre fondo de otro color: letras naranjas, rojas o
    // amarillas que en gris se confunden con el papel. Solo se acepta si no
    // pierde letras y la lectura sale más segura.
    const QImage colored = coloredInkBinary(crop);
    if (qEnvironmentVariableIsSet("ET_OCR_DEBUG"))
        fprintf(stderr, "OCREENH crop=%dx%d light=%d colored=%d best=[%s] %.2f\n",
                crop.width(), crop.height(), light.isNull() ? 0 : 1,
                colored.isNull() ? 0 : 1, qUtf8Printable(best.recognition.text),
                best.recognition.confidence);
    if (!colored.isNull()) {
        // La máscara de color puede traer restos de las columnas vecinas en las
        // filas de arriba y abajo (el recorte es más ancho que la columna). Se
        // deja solo la banda central de tinta con un margen blanco pequeño, lo
        // que además estabiliza los signos finales.
        QImage coloredCrop = colored;
        const int maskW = colored.width();
        const int maskH = colored.height();
        QVector<int> rowInk(maskH, 0);
        int maxRowInk = 0;
        for (int y = 0; y < maskH; ++y) {
            const uchar *line = colored.constScanLine(y);
            for (int x = 0; x < maskW; ++x) {
                if (line[x] < 128)
                    ++rowInk[y];
            }
            maxRowInk = std::max(maxRowInk, rowInk.at(y));
        }
        if (maxRowInk >= 8) {
            const int rowLimit = std::max(2, maxRowInk * 3 / 10);
            const int center = maskH / 2;
            int top = center;
            int bottom = center;
            while (top > 0
                   && (rowInk.at(top - 1) >= rowLimit
                       || (top > 1 && rowInk.at(top - 2) >= rowLimit)))
                --top;
            while (bottom + 1 < maskH
                   && (rowInk.at(bottom + 1) >= rowLimit
                       || (bottom + 2 < maskH && rowInk.at(bottom + 2) >= rowLimit)))
                ++bottom;
            top = std::max(0, top - 2);
            bottom = std::min(maskH - 1, bottom + 2);
            const int bandH = bottom - top + 1;
            if (bandH >= 8 && bandH < maskH) {
                const int padX = std::max(2, bandH / 6);
                const int padY = std::max(4, bandH / 3);
                coloredCrop = QImage(maskW + 2 * padX, bandH + 2 * padY,
                                     QImage::Format_Grayscale8);
                coloredCrop.fill(255);
                for (int y = 0; y < bandH; ++y) {
                    const uchar *source = colored.constScanLine(top + y);
                    uchar *target = coloredCrop.scanLine(padY + y);
                    std::copy(source, source + maskW, target + padX);
                }
            }
        }
        const LineReading candidate = readLine(coloredCrop, language);
        if (qEnvironmentVariableIsSet("ET_OCR_DEBUG"))
            fprintf(stderr, "OCREENH colored=[%s] %.2f\n",
                    qUtf8Printable(candidate.recognition.text),
                    candidate.recognition.confidence);
        const QString text = candidate.recognition.text.trimmed();
        if (candidate.recognition.ok && !text.isEmpty()
            && countLetters(text) >= countLetters(best.recognition.text)) {
            const bool moreLetters =
                countLetters(text) > countLetters(best.recognition.text);
            const double margin = moreLetters ? -0.08 : 0.06;
            // Mismas letras y solo cambia el signo final: la máscara limpia
            // suele ver mejor el punto chino que el recorte original.
            const QString bestTrim = best.recognition.text.trimmed();
            const bool finalMarkFix = !moreLetters && text.size() > 1
                && text.size() == bestTrim.size()
                && text.left(text.size() - 1) == bestTrim.left(bestTrim.size() - 1)
                && text.endsWith(QChar(0x3002))
                && (bestTrim.endsWith(QChar(0xFF01)) || bestTrim.endsWith(QLatin1Char('!')));
            if (candidate.recognition.confidence >= best.recognition.confidence + margin
                || (finalMarkFix
                    && candidate.recognition.confidence >= best.recognition.confidence - 0.02)
                || (best.recognition.confidence < 0.6
                    && candidate.recognition.confidence >= 0.6))
                best = candidate;
        }
    }
    // Texto negro con un trazo de color encima (círculo rojo, subrayado) o un
    // fondo de globo de color: se quita el color y se queda la tinta neutra.
    const QImage neutral = neutralInkBinary(crop);
    if (!neutral.isNull()) {
        const LineReading candidate = readLine(neutral, language);
        const QString text = candidate.recognition.text.trimmed();
        if (candidate.recognition.ok && !text.isEmpty()
            && countLetters(text) >= countLetters(best.recognition.text)) {
            const bool moreLetters =
                countLetters(text) > countLetters(best.recognition.text);
            const double margin = moreLetters ? -0.08 : 0.05;
            if (candidate.recognition.confidence >= best.recognition.confidence + margin)
                best = candidate;
        }
    }
    return best;
}

OcrResponse OnnxOcrPlugin::detect(const OcrRequest &request)
{
    OcrResponse response;
    response.engine = id();

    if (request.image.isNull()) {
        response.error = tr("No hay imagen para analizar.");
        return response;
    }

    auto report = [&request](const QString &stage, int step, int total) {
        return !request.control || request.control->reportProgress(stage, step, total);
    };
    auto cancelledResponse = [&response] {
        response.cancelled = true;
        response.ok = false;
        response.regions.clear();
        return response;
    };
    if (request.control && request.control->isCancelled())
        return cancelledResponse();

    QElapsedTimer totalTimer;
    totalTimer.start();
    QElapsedTimer phase;

    // La caché se consulta antes de cargar los modelos: una segunda pasada sobre
    // la misma imagen no debe pagar ni la carga ni la inferencia.
    const QString modelsDirectory =
        QCoreApplication::applicationDirPath() + QStringLiteral("/models");
    const QString key =
        ocrCacheKey(request.image, request.language, modelsDirectory, kPipelineVersion,
                    request.alternatives);
    {
        QMutexLocker locker(&m_cacheMutex);
        if (const OcrResponse *cached = m_cache.object(key)) {
            OcrResponse hit = *cached;
            hit.metrics = OcrMetrics{};
            hit.metrics.cacheHit = true;
            hit.metrics.totalMs = totalTimer.elapsed();
            return hit;
        }
    }

    QString engineError;
    phase.start();
    if (!m_detector.ensureLoaded(&engineError)) {
        response.error = engineError;
        return response;
    }
    if (!m_recognizer.ensureLoaded(&engineError)) {
        response.error = engineError;
        return response;
    }
    const bool asian = request.language.startsWith(QLatin1String("zh"))
                       || request.language.startsWith(QLatin1String("ja"));
    const bool koreanScript = request.language.startsWith(QLatin1String("ko"));
    const bool russianScript = request.language.startsWith(QLatin1String("ru"));
    {
        // Se cargan aquí para atribuir su coste a la fase de carga, en lugar de
        // esconderlo en la primera línea reconocida.
        QString optionalError;
        if (koreanScript)
            m_koreanRecognizer.ensureLoaded(&optionalError);
        else if (russianScript)
            m_russianRecognizer.ensureLoaded(&optionalError);
        else {
            m_latinRecognizer.ensureLoaded(&optionalError);
            m_englishRecognizer.ensureLoaded(&optionalError);
        }
    }
    const qint64 loadMs = phase.elapsed();

    if (!report(tr("Detectando regiones"), 0, 1))
        return cancelledResponse();
    phase.restart();
    // Imagen muy estrecha (tira de 93 px, viñeta pequeña): el detector no ve
    // los glifos de 8-10 px. Se detecta sobre una copia ampliada 2x y las
    // cajas vuelven a las coordenadas originales.
    QImage detectionImage = request.image;
    double detectionScale = 1.0;
    {
        const int minSide = std::min(request.image.width(), request.image.height());
        const int maxSide = std::max(request.image.width(), request.image.height());
        if (minSide < 128 && maxSide <= 1600) {
            detectionScale = 2.0;
            detectionImage = request.image.scaled(request.image.width() * 2,
                                                  request.image.height() * 2,
                                                  Qt::IgnoreAspectRatio,
                                                  Qt::SmoothTransformation);
        }
    }
    auto scaleBack = [detectionScale](QVector<QRectF> &list) {
        if (detectionScale == 1.0)
            return;
        for (QRectF &rect : list)
            rect = QRectF(rect.x() / detectionScale, rect.y() / detectionScale,
                          rect.width() / detectionScale, rect.height() / detectionScale);
    };
    QVector<double> boxAngles;
    QVector<QRectF> boxes = m_detector.detect(detectionImage, &boxAngles);
    scaleBack(boxes);
    mergeSameLineBoxes(&boxes, &boxAngles);
    // Rótulos de color sobre fondo oscuro: en gris apenas hay contraste. Se
    // hace una pasada de detección sobre la máscara de tinta de color y se
    // añaden las cajas que no estaban ya.
    {
        double colorInk = 0.0;
        const QImage colorMask = coloredDetectionMask(request.image, &colorInk);
        if (!colorMask.isNull()) {
            const QImage small = request.image.scaled(64, 64, Qt::IgnoreAspectRatio,
                                                      Qt::SmoothTransformation)
                                     .convertToFormat(QImage::Format_RGB32);
            qint64 lumSum = 0;
            for (int y = 0; y < small.height(); ++y) {
                const QRgb *line = reinterpret_cast<const QRgb *>(small.constScanLine(y));
                for (int x = 0; x < small.width(); ++x) {
                    const QRgb p = line[x];
                    lumSum += (qRed(p) * 77 + qGreen(p) * 150 + qBlue(p) * 29) >> 8;
                }
            }
            const qint64 lumCount = static_cast<qint64>(small.width()) * small.height();
            const bool darkPage = lumCount > 0 && lumSum / lumCount < 110;
            if (darkPage) {
                QVector<double> colorAngles;
                const QVector<QRectF> colorBoxes = m_detector.detect(colorMask, &colorAngles);
                for (const QRectF &candidate : colorBoxes) {
                    if (candidate.width() < 8.0 || candidate.height() < 8.0)
                        continue;
                    bool covered = false;
                    for (const QRectF &existing : boxes) {
                        const QRectF shared = existing.intersected(candidate);
                        if (!shared.isEmpty()
                            && shared.width() * shared.height()
                                   > candidate.width() * candidate.height() * 0.5) {
                            covered = true;
                            break;
                        }
                    }
                    if (!covered) {
                        boxes.append(candidate);
                        boxAngles.append(0.0);
                    }
                }
            }
        }
    }
    // Segunda pasada con la imagen girada: una columna vertical de japonés o
    // chino solo se ve bien como línea horizontal. Solo se queda lo que de
    // verdad es una columna y no repite una línea ya detectada.
    struct Candidate {
        QRectF rect;
        bool vertical = false;
        /// La caja ya está ajustada a la columna: no hay que recortarla otra vez.
        bool tight = false;
        /// Inclinación de la línea, como la da el detector.
        double angle = 0.0;
    };
    QVector<QRectF> rotated;
    // La pasada girada cuesta casi lo mismo que la normal. En chino y japonés
    // se hace siempre. En automático solo se hace si la pasada directa ve
    // columnas (cajas más altas que anchas) o si la página sale casi vacía:
    // en una página latina normal no aporta nada.
    bool rotatedNeeded = asian;
    if (!rotatedNeeded && request.language.startsWith(QLatin1String("auto"))) {
        int tallBoxes = 0;
        for (const QRectF &box : boxes) {
            if (box.height() > box.width() * 1.4)
                ++tallBoxes;
        }
        rotatedNeeded = tallBoxes > 0 || boxes.size() < 6;
    }
    if (rotatedNeeded) {
        rotated = m_detector.detectRotated(detectionImage);
        scaleBack(rotated);
    }
    const bool debugTargets = qEnvironmentVariableIsSet("ET_OCR_DEBUG");
    if (debugTargets) {
        for (int i = 0; i < boxes.size(); ++i)
            fprintf(stderr, "OCRDET box %d x=%.0f y=%.0f %.0fx%.0f a=%.1f\n", i + 1,
                    boxes.at(i).x(), boxes.at(i).y(), boxes.at(i).width(),
                    boxes.at(i).height(), boxAngles.value(i, 0.0));
        for (int i = 0; i < rotated.size(); ++i)
            fprintf(stderr, "OCRDET rot %d x=%.0f y=%.0f %.0fx%.0f\n", i + 1,
                    rotated.at(i).x(), rotated.at(i).y(), rotated.at(i).width(),
                    rotated.at(i).height());
    }

    QVector<QRectF> columns;
    for (const QRectF &box : rotated) {
        if (box.height() < box.width() * 1.2)
            continue;
        // Una caja girada cubierta por una línea horizontal no es una columna:
        // es el mismo texto visto al revés. Un fragmento alto y estrecho del
        // detector directo no tapa la columna: es parte de la misma columna, y
        // descontarlo hacía perder columnas cortas ("何？", "この空間") o el
        // final de una columna ("くーん!!") que el detector directo partió en
        // trozos apilados.
        // Una mancha mucho mayor que la columna (el SFX enorme que queda al
        // lado del globo) tampoco la tapa: la mancha no es la misma línea vista
        // al revés, y su solape borraba todas las columnas del globo. Solo
        // cuenta una caja de tamaño parecido al de la columna.
        const double area = box.width() * box.height();
        double covered = 0.0;
        for (const QRectF &other : boxes) {
            if (other.height() > other.width() * 0.8)
                continue;
            if (area > 0.0 && other.width() * other.height() > area * 4.0)
                continue;
            const QRectF shared = other.intersected(box);
            if (!shared.isEmpty())
                covered += shared.width() * shared.height();
        }
        if (area > 0.0 && covered > area * 0.7)
            continue;
        // La caja es más ancha que la columna: se ajusta a la tinta del tramo
        // central para no leer también la columna vecina.
        const QRect tightened = columnCropRect(request.image, box.toAlignedRect());
        if (tightened.height() < 18 || tightened.width() < 6)
            continue;

        for (const QRect &piece : splitColumns(request.image, tightened)) {
            const QRectF rect(piece);
            if (rect.height() < 18.0 || rect.width() < 6.0)
                continue;
            // Una columna de verdad es más alta que ancha. Las franjas casi
            // cuadradas son trozos de dibujo que el giro confunde; las columnas
            // cortas de dos glifos ("何？") también pasan.
            if (rect.height() < rect.width() * 1.8)
                continue;

            // Trozo ya contenido en una columna conocida: no se repite como
            // bloque aparte.
            bool inside = false;
            double shared = 0.0;
            for (const QRectF &other : columns) {
                const QRectF overlap = other.intersected(rect);
                const double area = overlap.isEmpty() ? 0.0 : overlap.width() * overlap.height();
                if (area > rect.width() * rect.height() * 0.8) {
                    inside = true;
                    break;
                }
                shared = std::max(shared, area);
            }
            if (inside)
                continue;

            // La misma columna vista dos veces: se une. El solape se mide
            // entre este par, no contra la columna más cercana de la lista: con
            // una sola medida compartida, una columna ancha de una zona se
            // fusionaba con otras lejanas y salía un bloque que abarcaba medio
            // cartel.
            bool duplicate = false;
            const double rectArea = rect.width() * rect.height();
            for (QRectF &other : columns) {
                const double otherArea = other.width() * other.height();
                const double minArea = std::min(otherArea, rectArea);
                if (minArea <= 0.0)
                    continue;
                const QRectF overlap = other.intersected(rect);
                const double overlapArea =
                    overlap.isEmpty() ? 0.0 : overlap.width() * overlap.height();
                if (overlapArea / minArea > 0.8) {
                    other = other.united(rect);
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate)
                columns.append(rect);
        }
    }
    if (debugTargets) {
        for (int i = 0; i < columns.size(); ++i)
            fprintf(stderr, "OCRDET precol %d x=%.0f y=%.0f %.0fx%.0f\n", i + 1,
                    columns.at(i).x(), columns.at(i).y(), columns.at(i).width(),
                    columns.at(i).height());
    }
    // Columnas que se pisan: el detector devolvió dos ventanas del mismo globo
    // y una lee también la tinta de la vecina. Se vuelven a separar sobre la
    // unión, que tiene el hueco de las dos columnas bien centrado.
    for (int pass = 0; pass < 4; ++pass) {
        bool changed = false;
        for (int i = 0; i < columns.size() && !changed; ++i) {
            for (int j = i + 1; j < columns.size(); ++j) {
                const QRectF overlap = columns.at(i).intersected(columns.at(j));
                if (overlap.width() <= 2.0 || overlap.height() <= 0.0)
                    continue;
                const QRect united = columns.at(i).united(columns.at(j)).toAlignedRect();
                const QVector<QRect> pieces = splitColumns(request.image, united);
                if (pieces.size() < 2)
                    continue;
                columns.removeAt(j);
                columns.removeAt(i);
                for (const QRect &piece : pieces) {
                    if (piece.height() >= 40 && piece.width() >= 8)
                        columns.append(QRectF(piece));
                }
                changed = true;
                break;
            }
        }
        if (!changed)
            break;
    }

    if (debugTargets) {
        for (int i = 0; i < columns.size(); ++i)
            fprintf(stderr, "OCRDET col %d x=%.0f y=%.0f %.0fx%.0f\n", i + 1,
                    columns.at(i).x(), columns.at(i).y(), columns.at(i).width(),
                    columns.at(i).height());
    }
    // Orden de lectura de columnas: de derecha a izquierda y, dentro de cada
    // columna, de arriba abajo. Es el orden en que se lee el chino y el japonés
    // vertical, y el que se espera al revisar los bloques numerados.
    std::sort(columns.begin(), columns.end(), [](const QRectF &a, const QRectF &b) {
        if (std::abs(a.left() - b.left()) > 8.0)
            return a.left() > b.left();
        return a.top() < b.top();
    });

    QVector<Candidate> targets;
    for (int index = 0; index < boxes.size(); ++index) {
        // Las cajas horizontales dentro de una columna no se descartan aquí:
        // el detector girado también produce franjas del dibujo, y descartar
        // antes de reconocer borraba texto real. Se quitan después, solo si la
        // columna se reconoce de verdad (ver el filtro final de regiones).
        // Varias líneas del mismo globo llegan como una sola caja: se parten
        // por sus renglones antes de leerlas, o se pierde todo menos una.
        const QVector<QRect> stacked = splitStackedLines(request.image, boxes.at(index).toAlignedRect());
        if (stacked.size() >= 2) {
            for (const QRect &line : stacked)
                targets.append({QRectF(line), false, false, boxAngles.value(index, 0.0)});
            continue;
        }
        targets.append({boxes.at(index), false, false, boxAngles.value(index, 0.0)});
    }
    for (const QRectF &column : columns)
        targets.append({column, true, true, 0.0});

    const qint64 detectMs = phase.elapsed();
    if (!report(tr("Detectando regiones"), 1, 1))
        return cancelledResponse();
    if (targets.isEmpty()) {
        response.ok = true;
        response.warnings.append(tr("No se encontraron regiones de texto en la imagen."));
        response.metrics.loadMs = loadMs;
        response.metrics.detectMs = detectMs;
        response.metrics.totalMs = totalTimer.elapsed();
        QMutexLocker locker(&m_cacheMutex);
        m_cache.insert(key, new OcrResponse(response), 1);
        return response;
    }

    if (qEnvironmentVariableIsSet("ET_OCR_TARGETS")) {
        for (int index = 0; index < targets.size(); ++index) {
            const Candidate &target = targets.at(index);
            fprintf(stdout, "TARGET %02d x=%d y=%d %dx%d vertical=%d angulo=%.1f\n",
                    index + 1, qRound(target.rect.x()), qRound(target.rect.y()),
                    qRound(target.rect.width()), qRound(target.rect.height()),
                    target.vertical ? 1 : 0, target.angle);
        }
    }

    const QRect imageBounds(QPoint(0, 0), request.image.size());
    int discarded = 0;
    qint64 preprocessMs = 0;
    qint64 inferenceMs = 0;
    qint64 postprocessMs = 0;
    auto addPhase = [&phase](qint64 &bucket) { bucket += phase.restart(); };

    // --- Preparación de cada línea -------------------------------------------
    // Recortar, girar las columnas y descartar tapadas no usa el modelo. Se
    // hace seguido y se guarda para poder leer después todas de una vez.
    struct PreparedLine {
        bool valid = false;
        bool vertical = false;
        QRect cropRect;
        QImage crop;
    };
    QVector<PreparedLine> prepared(targets.size());
    int pendingLines = 0;
    for (int boxIndex = 0; boxIndex < targets.size(); ++boxIndex) {
        const QRectF &box = targets.at(boxIndex).rect;
        const bool detectedVertical = targets.at(boxIndex).vertical;
        const bool tightColumn = targets.at(boxIndex).tight;
        QRect cropRect = box.toAlignedRect();
        if (cropRect.isEmpty())
            continue;
        cropRect &= imageBounds;
        if (cropRect.width() < 4 || cropRect.height() < 4)
            continue;

        phase.restart();
        // Columna vertical (japonés y chino): se gira 90° en sentido
        // antihorario para que el motor la lea de arriba abajo como una línea
        // horizontal. La caja del bloque no cambia: el usuario la ve en su
        // sitio de la imagen.
        const bool vertical = detectedVertical || looksVertical(request.image, cropRect);
        QImage crop;
        if (vertical) {
            if (!tightColumn) {
                cropRect = columnCropRect(request.image, cropRect);
                // Caja propia estrecha y corta (una línea de columna): el ajuste
                // a la tinta la ensancha hasta la columna vecina. Se limita el
                // crecimiento a su caja más un margen pequeño.
                const int boxWidth = int(box.width());
                if (boxWidth > 0 && boxWidth <= 28 && box.height() <= 160
                    && cropRect.width() > boxWidth + 16) {
                    const int limited = boxWidth + 16;
                    const int left = std::clamp(int(box.center().x()) - limited / 2,
                                                imageBounds.left(),
                                                imageBounds.right() - limited + 1);
                    cropRect = QRect(left, cropRect.top(), limited, cropRect.height());
                }
                // Un trozo que cae dentro de una columna ya conocida es la
                // misma columna vista otra vez: no se repite como bloque.
                bool covered = false;
                for (const QRectF &column : columns) {
                    const QRectF overlap = column.intersected(QRectF(cropRect));
                    if (!overlap.isEmpty()
                        && overlap.width() * overlap.height()
                               > cropRect.width() * cropRect.height() * 0.8) {
                        covered = true;
                        break;
                    }
                }
                if (covered)
                    continue;
            }
            // La columna girada NO se recorta con textCropRect: en el recorte
            // horizontal esa función quita filas (alto de la letra), pero aquí
            // las filas son el ancho de la columna y separan radicales del mismo
            // glifo: recortarlas cortaba "别" en "易" y "お" en un trazo. El
            // recorte de la columna ya viene ajustado por columnCropRect.
            QImage turned = request.image.copy(cropRect)
                                .transformed(QTransform().rotate(-90), Qt::SmoothTransformation);
            crop = turned;

        } else {
            cropRect = textCropRect(request.image, cropRect);
            crop = request.image.copy(cropRect);
        }
        addPhase(preprocessMs);
        prepared[boxIndex].valid = true;
        prepared[boxIndex].vertical = vertical;
        prepared[boxIndex].cropRect = cropRect;
        prepared[boxIndex].crop = crop;
        ++pendingLines;
    }

    // --- Columnas pegadas: el ensanchado no debe invadir la vecina -----------
    // El ajuste a la tinta ensancha cada columna hasta su borde. Con dibujo
    // detrás, dos columnas vecinas se tocan y el recorte de una incluye la
    // otra. Se corta por el hueco entre ambas, y solo si ese hueco es blanco de
    // verdad: así no se toca una columna que hoy se lee bien.
    QVector<int> columnIndexes;
    for (int index = 0; index < prepared.size(); ++index) {
        if (prepared.at(index).valid && prepared.at(index).vertical)
            columnIndexes.append(index);
    }
    auto turnColumn = [&request](const QRect &rect) {
        return request.image.copy(rect).transformed(QTransform().rotate(-90),
                                                    Qt::SmoothTransformation);
    };
    auto inkRatio = [&request](int left, int right, int top, int bottom) {
        const QRect area = QRect(QPoint(left, top), QPoint(right, bottom)) & request.image.rect();
        if (area.width() <= 0 || area.height() <= 0)
            return 1.0;
        const QImage gray = request.image.copy(area).convertToFormat(QImage::Format_Grayscale8);
        qint64 ink = 0;
        for (int y = 0; y < gray.height(); ++y) {
            const uchar *line = gray.constScanLine(y);
            for (int x = 0; x < gray.width(); ++x)
                ink += line[x] < 200 ? 1 : 0;
        }
        return double(ink) / (gray.width() * gray.height());
    };
    for (int a = 0; a < columnIndexes.size(); ++a) {
        for (int b = a + 1; b < columnIndexes.size(); ++b) {
            PreparedLine &first = prepared[columnIndexes.at(a)];
            PreparedLine &second = prepared[columnIndexes.at(b)];
            const QRectF overlap = QRectF(first.cropRect).intersected(QRectF(second.cropRect));
            if (overlap.width() < 4.0 || overlap.height() < 20.0)
                continue;
            if (overlap.height()
                < 0.5 * std::min(first.cropRect.height(), second.cropRect.height()))
                continue;
            const bool firstIsLeft = first.cropRect.center().x() < second.cropRect.center().x();
            PreparedLine &left = firstIsLeft ? first : second;
            PreparedLine &right = firstIsLeft ? second : first;
            const int seam = int((left.cropRect.center().x() + right.cropRect.center().x()) / 2);
            if (seam <= left.cropRect.left() || seam > right.cropRect.right())
                continue;
            const int top = int(overlap.top());
            const int bottom = int(overlap.bottom());
            const int leftCenter = int(left.cropRect.center().x());
            const int rightCenter = int(right.cropRect.center().x());
            const double seamInk = inkRatio(seam - 2, seam + 2, top, bottom);
            const double columnInk =
                std::min(inkRatio(leftCenter - 2, leftCenter + 2, top, bottom),
                         inkRatio(rightCenter - 2, rightCenter + 2, top, bottom));
            if (columnInk <= 0.0 || seamInk > columnInk * 0.35)
                continue;
            QRect leftRect = left.cropRect;
            leftRect.setRight(seam - 1);
            QRect rightRect = right.cropRect;
            rightRect.setLeft(seam);
            if (leftRect.width() < 10 || rightRect.width() < 10)
                continue;
            left.cropRect = leftRect;
            left.crop = turnColumn(leftRect);
            right.cropRect = rightRect;
            right.crop = turnColumn(rightRect);
        }
    }

    // --- Reconocimiento de todas las líneas ----------------------------------
    // Una sesión de ONNX se puede usar desde varios hilos, así que el mismo
    // modelo reparte el trabajo sin cargar copias en memoria. La lectura extra
    // de poco contraste sigue dentro de cada línea, pero no se repite ninguna
    // escala que ya se haya descartado.
    QVector<LineReading> readings(targets.size());
    phase.restart();
    const int workers = std::clamp(QThread::idealThreadCount() - 1, 1, 4);
    auto readOne = [this, &prepared, &readings, &request](int index) {
        const PreparedLine &line = prepared.at(index);
        if (!line.valid)
            return;
        LineReading reading = readLine(line.crop, request.language);
        bool tryEnhanced = !reading.recognition.ok || reading.recognition.confidence < 0.6;
        // Rótulo con relleno claro y contorno: la lectura directa puede salir
        // con confianza media pero equivocada ("RMFAN" por "I'M FLYING!?").
        // Solo se prueba si el recorte tiene de verdad tinta clara interior,
        // tinta de color o un fondo de color. Una columna vertical o texto CJK de
        // confianza media también entra: una letra fina a 48 px sale segura y
        // equivocada.
        if (!tryEnhanced && reading.recognition.confidence < 0.9
            && (!lightFillBinary(line.crop).isNull()
                || !coloredInkBinary(line.crop).isNull()
                || !neutralInkBinary(line.crop).isNull()
                || (line.vertical && reading.recognition.confidence < 0.85)))
            tryEnhanced = true;
        if (tryEnhanced)
            reading = readEnhanced(line.crop, request.language, reading);
        // En automático, una columna vertical casi siempre es CJK aun cuando el
        // modelo la lea como letras latinas sueltas ("caa" por «何!?»). Se
        // prueba el modelo CJK como japonés y se queda si trae CJK de verdad.
        if (line.vertical && request.language.startsWith(QLatin1String("auto"))
            && !containsHangul(reading.recognition.text)
            && (!containsCjk(reading.recognition.text)
                || reading.recognition.confidence < 0.8)) {
            const LineReading alt = readLine(line.crop, QStringLiteral("ja"));
            if (alt.recognition.ok && containsCjk(alt.recognition.text)
                && !containsHangul(alt.recognition.text)
                && alt.recognition.confidence > reading.recognition.confidence + 0.04)
                reading = alt;
        }
        // Columna vertical estrecha: el suavizado de Qt emborrona los trazos
        // y el modelo pierde kana pequeños y rayas (たねケンを, やるじん,
        // ハブネク。). Se reintenta con reescalado Lanczos, con y sin margen
        // blanco, y se acepta solo si añade glifos sin bajar la confianza más
        // de 0,10.
        if (line.vertical && line.crop.height() >= 6 && line.crop.height() <= 28
            && reading.recognition.ok && containsCjk(reading.recognition.text)
            && !containsHangul(reading.recognition.text)) {
            // La raya de vocal larga no cuenta como glifo nuevo: añadir una
            // «ー» donde no toca (ハンテル → ハンテール) no es una mejora.
            const auto withoutLongVowel = [](const QString &value) {
                QString out;
                for (const QChar ch : value) {
                    if (ch != QChar(0x30FC) && ch != QLatin1Char('-'))
                        out.append(ch);
                }
                return out;
            };
            const int baseCjk = countCjkChars(withoutLongVowel(reading.recognition.text));
            const int baseCjkAll = countCjkChars(reading.recognition.text);
            Recognition bestRetry;
            bool hasRetry = false;
            const QImage padded = withWhiteMargin(line.crop, 0.12);
            const QVector<QImage> variants{
                padded,
                et::lanczosResample(padded, int(std::lround(padded.width() * 1.5)),
                                    int(std::lround(padded.height() * 1.5)))};
            for (const QImage &variant : variants) {
                const Recognition retry = m_recognizer.recognizeLanczos(variant, 48);
                const QString retryText = retry.text.trimmed();
                if (qEnvironmentVariableIsSet("ET_OCR_DEBUG"))
                    fprintf(stderr, "OCRLANCZOS try %dx%d [%s] %.2f base=[%s] %.2f\n",
                            variant.width(), variant.height(), qUtf8Printable(retryText),
                            retry.confidence, qUtf8Printable(reading.recognition.text),
                            reading.recognition.confidence);
                if (!retry.ok || retryText.isEmpty() || !containsCjk(retryText)
                    || containsHangul(retryText))
                    continue;
                if (countCjkChars(withoutLongVowel(retryText)) <= baseCjk
                    || countCjkChars(retryText) < baseCjkAll)
                    continue;
                if (retry.confidence < reading.recognition.confidence - 0.10)
                    continue;
                if (!hasRetry
                    || countCjkChars(retryText) > countCjkChars(bestRetry.text)
                    || (countCjkChars(retryText) == countCjkChars(bestRetry.text)
                        && retry.confidence > bestRetry.confidence)) {
                    bestRetry = retry;
                    bestRetry.text = retryText;
                    hasRetry = true;
                }
            }
            if (hasRetry) {
                if (qEnvironmentVariableIsSet("ET_OCR_DEBUG"))
                    fprintf(stderr, "OCRLANCZOS [%s] %.2f -> [%s] %.2f\n",
                            qUtf8Printable(reading.recognition.text),
                            reading.recognition.confidence, qUtf8Printable(bestRetry.text),
                            bestRetry.confidence);
                reading.recognition = bestRetry;
                reading.engine = &m_recognizer;
                reading.height = 48;
            }
        }
        readings[index] = reading;
    };
    if (pendingLines >= 6 && workers > 1) {
        std::atomic<int> next{0};
        std::vector<std::thread> threads;
        threads.reserve(workers);
        for (int worker = 0; worker < workers; ++worker) {
            threads.emplace_back([&next, &prepared, &readOne]() {
                for (;;) {
                    const int index = next.fetch_add(1);
                    if (index >= prepared.size())
                        return;
                    readOne(index);
                }
            });
        }
        for (std::thread &thread : threads)
            thread.join();
    } else {
        for (int index = 0; index < prepared.size(); ++index)
            readOne(index);
    }
    addPhase(inferenceMs);

    for (int boxIndex = 0; boxIndex < targets.size(); ++boxIndex) {
        // Cancelación entre regiones: lo reconocido hasta aquí se descarta.
        if (!report(tr("Reconociendo texto"), boxIndex, targets.size()))
            return cancelledResponse();
        const PreparedLine &line = prepared.at(boxIndex);
        if (!line.valid)
            continue;
        const QRectF &box = targets.at(boxIndex).rect;
        QRect cropRect = line.cropRect;
        const bool vertical = line.vertical;
        const QImage crop = line.crop;
        LineReading reading = readings.at(boxIndex);
        // Recorte que corresponde a la lectura aceptada. Si se endereza, la
        // separación de palabras se mide sobre la imagen girada.
        QImage ocrCrop = crop;

        // Rótulo ladeado: la línea llega como una sola palabra pegada ("NICETO"
        // en vez de "NICE TO") o con poca confianza. El detector ya da la
        // inclinación de cada mancha de texto, así que basta girar el recorte
        // por ese ángulo, que es como el modelo lee bien. El bloque no cambia
        // de sitio: solo se gira lo que va al OCR.
        bool deskewed = false;
        const QString directText = reading.recognition.text.trimmed();
        const bool joinedWords = !directText.contains(QLatin1Char(' '))
                                 && countLetters(directText) >= 4
                                 && cropRect.width() > cropRect.height() * 1.3;
        const double tilt = targets.at(boxIndex).angle;
        if (!vertical && std::abs(tilt) >= 1.0
            && (directText.isEmpty() || joinedWords
                || reading.recognition.confidence < 0.85)) {
            const int directLetters = countLetters(directText);
            const double directConfidence =
                reading.recognition.ok ? reading.recognition.confidence : 0.0;
            // Franja orientada: la caja axis-aligned de una línea ladeada pisa
            // la línea vecina (la nota pequeña bajo "THE MOON" quedaba tapada
            // por la base de "MOON"). Se recorta una franja paralela al texto,
            // ya enderezada, y se ajusta a sus filas de tinta.
            {
                const double radians = tilt * M_PI / 180.0;
                const double c = std::abs(std::cos(radians));
                const double s = std::abs(std::sin(radians));
                const double det = c * c - s * s;
                double length = 0.0;
                double thickness = 0.0;
                if (det > 0.15) {
                    length = (box.width() * c - box.height() * s) / det;
                    thickness = (box.height() * c - box.width() * s) / det;
                }
                if (length < 8.0) {
                    length = std::max(box.width(), box.height());
                    thickness = std::min(box.width(), box.height());
                }
                // Igual que en fittedLineQuad: la franja se pide generosa
                // porque la caja del detector es más fina que la letra; luego
                // textCropRect se queda con la banda de tinta central.
                const double margin = std::clamp(box.height() * 0.6, 8.0, 160.0);
                const double stripLength =
                    std::max(16.0, std::max(length, box.width()) + 2.0 * margin);
                const double stripThickness = std::max(
                    16.0, std::max({thickness + 2.0 * margin,
                                    box.height() * 2.0 + 2.0 * margin}));
                const QPolygonF strip =
                    et::orientedQuad(box.center(), stripLength, stripThickness, tilt);
                QImage turned = et::cropBlockRegion(request.image, box, strip, 0);
                if (!turned.isNull()) {
                    turned = turned.copy(textCropRect(turned, turned.rect()));
                    if (turned.width() >= 16 && turned.height() >= 8) {
                        const LineReading candidate = readLine(turned, request.language);
                        const QString candidateText = candidate.recognition.text.trimmed();
                        if (candidate.recognition.ok && !candidateText.isEmpty()
                            && countLetters(candidateText) >= directLetters
                            && candidate.recognition.confidence >= directConfidence - 0.05) {
                            reading = candidate;
                            ocrCrop = turned;
                            deskewed = true;
                        }
                    }
                }
            }
            // Respaldo: si la franja no da una lectura válida, se prueba el
            // recorte rectangular girado como antes.
            QImage source;
            if (!deskewed) {
                QRect lineBox = box.toAlignedRect() & imageBounds;
                lineBox.adjust(-lineBox.width() / 10, -lineBox.height() / 3,
                               lineBox.width() / 10, lineBox.height() / 3);
                lineBox &= imageBounds;
                source = request.image.copy(lineBox);
                for (const double degrees : {tilt, -tilt}) {
                    QImage turned = rotateOnWhite(source, degrees);
                    if (turned.isNull())
                        continue;
                    turned = turned.copy(textCropRect(turned, turned.rect()));
                    if (turned.width() < 16 || turned.height() < 8)
                        continue;
                    const LineReading candidate = readLine(turned, request.language);
                    const QString candidateText = candidate.recognition.text.trimmed();
                    // Una confianza alta no basta: un trozo de línea suelto ("ICET"
                    // por "NICE TO") puntúa más alto y pierde letras.
                    if (!candidate.recognition.ok || candidateText.isEmpty()
                        || countLetters(candidateText) < directLetters)
                        continue;
                    // La confianza no puede ser mucho peor, pero tampoco hace falta
                    // que supere a la lectura recta: si la recta venía pegada, ya
                    // está mal aunque se muestre segura.
                    if (candidate.recognition.confidence < directConfidence - 0.05)
                        continue;
                    reading = candidate;
                    ocrCrop = turned;
                    deskewed = true;
                    break;
                }
            }

            // Bloque de dos líneas que el detector dio como uno solo: ya
            // enderezado, se separan sus líneas y se leen por separado.
            if (!deskewed) {
                const QImage turned = rotateOnWhite(source, -tilt);
                if (!turned.isNull()) {
                    QVector<QRectF> lines = m_detector.detectPlain(turned, 2.0);
                    std::sort(lines.begin(), lines.end(), [](const QRectF &a, const QRectF &b) {
                        if (std::abs(a.top() - b.top())
                            > std::min(a.height(), b.height()) * 0.6)
                            return a.top() < b.top();
                        return a.left() < b.left();
                    });
                    QStringList parts;
                    double confidence = 0.0;
                    bool complete = lines.size() >= 2;
                    for (const QRectF &line : lines) {
                        QRect lineRect = line.toAlignedRect();
                        lineRect.adjust(-lineRect.width() / 20, -lineRect.height() / 4,
                                        lineRect.width() / 20, lineRect.height() / 4);
                        lineRect &= turned.rect();
                        if (lineRect.width() < 12 || lineRect.height() < 6)
                            continue;
                        const LineReading piece =
                            readLine(turned.copy(lineRect), request.language);
                        const QString part = piece.recognition.text.simplified();
                        if (!piece.recognition.ok || part.isEmpty()) {
                            complete = false;
                            break;
                        }
                        parts.append(part);
                        confidence += piece.recognition.confidence;
                    }
                    if (complete && parts.size() >= 2) {
                        const QString joined = parts.join(QLatin1Char(' '));
                        if (countLetters(joined) >= directLetters
                            && confidence / parts.size() >= directConfidence - 0.05) {
                            reading.recognition.ok = true;
                            reading.recognition.text = joined;
                            reading.recognition.confidence = confidence / parts.size();
                            deskewed = true;
                        }
                    }
                }
            }

            // Rótulo curvo: una sola inclinación no sirve para toda la línea.
            // Se parte en trozos cortos, cada trozo se endereza con su propia
            // inclinación y el texto se une en orden.
            if (!deskewed && std::abs(tilt) >= 15.0
                && source.width() > source.height() * 2.0) {
                const int pieces = 3;
                const int overlap = std::max(4, source.width() / 12);
                QStringList parts;
                bool complete = true;
                double confidence = 0.0;
                for (int piece = 0; piece < pieces && complete; ++piece) {
                    const int left = std::max(0, piece * source.width() / pieces - overlap);
                    const int right =
                        std::min(source.width(), (piece + 1) * source.width() / pieces + overlap);
                    QImage part = source.copy(QRect(left, 0, right - left, source.height()));
                    if (part.width() < 24 || part.height() < 8)
                        continue;
                    // Inclinación del trozo: la caja mayor que el detector ve en
                    // él. Si no hay ninguna clara, se usa la de la línea.
                    double pieceAngle = tilt;
                    QVector<double> pieceAngles;
                    const QVector<QRectF> pieceBoxes =
                        m_detector.detectPlain(part, 2.0, &pieceAngles);
                    double bestArea = 0.0;
                    for (int index = 0; index < pieceBoxes.size(); ++index) {
                        const QRectF &box = pieceBoxes.at(index);
                        const double area = box.width() * box.height();
                        const double angle = pieceAngles.value(index, 0.0);
                        if (area > bestArea && std::abs(angle) >= 8.0) {
                            bestArea = area;
                            pieceAngle = angle;
                        }
                    }
                    QImage turned = rotateOnWhite(part, pieceAngle);
                    if (turned.isNull()) {
                        complete = false;
                        break;
                    }
                    turned = turned.copy(textCropRect(turned, turned.rect()));
                    if (turned.width() < 16 || turned.height() < 8) {
                        complete = false;
                        break;
                    }
                    const LineReading pieceReading = readLine(turned, request.language);
                    const QString pieceText = pieceReading.recognition.text.simplified();
                    if (!pieceReading.recognition.ok || pieceText.isEmpty()) {
                        complete = false;
                        break;
                    }
                    parts.append(pieceText);
                    confidence += pieceReading.recognition.confidence;
                }
                if (complete && parts.size() >= 2) {
                    const QString joined = parts.join(QLatin1Char(' '));
                    if (countLetters(joined) >= directLetters
                        && confidence / parts.size() >= directConfidence - 0.05) {
                        reading.recognition.ok = true;
                        reading.recognition.text = joined;
                        reading.recognition.confidence = confidence / parts.size();
                        deskewed = true;
                    }
                }
            }
            addPhase(preprocessMs);
        }

        addPhase(inferenceMs);
        const Recognition &recognition = reading.recognition;
        QString text = recognition.text.simplified();
        if (qEnvironmentVariableIsSet("ET_OCR_DEBUG"))
            fprintf(stderr, "OCRLINE %dx [%dx%d %dx%d] conf=%.2f raw=[%s]\n", boxIndex,
                    cropRect.x(), cropRect.y(), cropRect.width(), cropRect.height(),
                    recognition.confidence, qUtf8Printable(text));
        if (!recognition.ok)
            continue;
        if (text.isEmpty() || recognition.confidence < kMinimumConfidence) {
            ++discarded;
            continue;
        }

        // Reconstruye los espacios de una línea latina reconociendo cada palabra.
        // Se intenta cuando la línea no tiene espacios, cuando hay dígitos
        // dudosos o cuando la tinta muestra más palabras separadas que espacios
        // en el texto (el modelo pega palabras: «THELABELSAYS»). Solo se acepta
        // si al quitar los espacios la unión coincide con la línea completa y
        // añade separaciones; así no se inventan huecos dentro de una palabra.
        // Una palabra reconocida aislada también corrige dígitos que en realidad
        // son letras (la S dibujada como 5, la I como 1).
        if (text.size() >= 3 && hasOnlyLatinScript(text)) {
            const QVector<WordSegment> segments = splitWords(ocrCrop);
            addPhase(preprocessMs);
            const bool gluedWords = segments.size() > countSpaces(text) + 1;
            const bool ocrDebug = qEnvironmentVariableIsSet("ET_OCR_DEBUG");
            if (ocrDebug) {
                fprintf(stderr, "OCRDBG line=[%s] size=%dx%d segments=%d spaces=%d glued=%d\n",
                        qUtf8Printable(text), ocrCrop.width(), ocrCrop.height(),
                        static_cast<int>(segments.size()), countSpaces(text), gluedWords ? 1 : 0);
            }
            if (segments.size() >= 2
                && (!text.contains(QLatin1Char(' ')) || hasConfusableDigits(text)
                    || gluedWords)) {
                QStringList words;
                bool reliable = true;
                for (const WordSegment &segment : segments) {
                    QRect wordRect(segment.left - 2, 0, segment.right - segment.left + 5,
                                   ocrCrop.height());
                    wordRect &= ocrCrop.rect();
                    const Recognition word =
                        reading.engine->recognize(ocrCrop.copy(wordRect), reading.height);
                    const QString wordText = word.text.simplified();
                    // La confianza de una palabra suelta es baja incluso cuando se
                    // lee bien; la validación contra la línea completa es la que
                    // decide si las separaciones son creíbles.
                    if (!word.ok || wordText.isEmpty()) {
                        reliable = false;
                        break;
                    }
                    if (ocrDebug)
                        fprintf(stderr, "OCRDBG   seg=%d..%d word=[%s]\n", segment.left,
                                segment.right, qUtf8Printable(wordText));
                    words.append(wordText);
                }
                addPhase(inferenceMs);
                if (reliable && !words.isEmpty()) {
                    QString joined = joinWordsKeepingPunctuation(text, words);
                    if (joined.isEmpty())
                        joined = words.join(QLatin1Char(' '));
                    QString compactJoined = joined;
                    compactJoined.remove(QLatin1Char(' '));
                    QString compactLine = text;
                    compactLine.remove(QLatin1Char(' '));
                    // Una diferencia de un carácter (una T por una I, una
                    // comilla distinta) no invalida las separaciones: la lectura
                    // por palabras suele ser más fiable que la línea completa.
                    const int tolerance = std::max(1, static_cast<int>(compactLine.size() / 12));
                    const bool onlyDigitsFixed = [&compactJoined, &compactLine] {
                        if (compactJoined.size() != compactLine.size())
                            return false;
                        bool changed = false;
                        for (int i = 0; i < compactLine.size(); ++i) {
                            const QChar lineChar = compactLine.at(i);
                            const QChar wordChar = compactJoined.at(i);
                            if (lineChar == wordChar)
                                continue;
                            if (!lineChar.isDigit() || !wordChar.isLetter())
                                return false;
                            changed = true;
                        }
                        return changed;
                    }();
                    // Si la línea ya traía algún espacio, solo se añaden
                    // separaciones cuando las letras no cambian: así una línea
                    // correcta como «A CERTAIN...» no se reescribe por partir
                    // los puntos en otro trazo.
                    const bool hadSpaces = text.contains(QLatin1Char(' '));
                    const bool sameLetters =
                        compactJoined.compare(compactLine, Qt::CaseInsensitive) == 0;
                    if (onlyDigitsFixed
                        || (editDistance(compactJoined, compactLine) <= tolerance
                            && countSpaces(joined) > countSpaces(text)
                            && (!hadSpaces || sameLetters))) {
                        if (ocrDebug)
                            fprintf(stderr, "OCRDBG   accepted joined=[%s] digits=%d\n",
                                    qUtf8Printable(joined), onlyDigitsFixed ? 1 : 0);
                        text = joined;
                    } else if (ocrDebug) {
                        fprintf(stderr, "OCRDBG   rejected joined=[%s] dist=%d\n",
                                qUtf8Printable(joined),
                                editDistance(compactJoined, compactLine));
                    }
                }
            }
        }

        // Signo pegado a la palabra siguiente: el modelo omite a veces el
        // espacio después de coma, exclamación o interrogación («AW,THANKS»).
        // Se separa solo si hay una letra a cada lado, para no tocar URLs,
        // cifras ni signos seguidos.
        {
            QString spaced;
            spaced.reserve(text.size() + 4);
            for (int index = 0; index < text.size(); ++index) {
                const QChar ch = text.at(index);
                spaced.append(ch);
                if (!QStringLiteral(",;:!?").contains(ch))
                    continue;
                if (index == 0 || !text.at(index - 1).isLetter())
                    continue;
                if (index + 1 < text.size() && text.at(index + 1).isLetter())
                    spaced.append(QLatin1Char(' '));
            }
            text = spaced;
        }

        text = fixShapeDigits(text);

        // Caja alta de la línea: una minúscula suelta entre mayúsculas es un
        // fallo del modelo («RIGHT NOw»). Se corrige aquí, después de
        // reconstruir los espacios por palabras, que también puede traerla.
        {
            int upper = 0;
            int lower = 0;
            for (const QChar character : text) {
                if (!character.isLetter())
                    continue;
                if (character.isUpper())
                    ++upper;
                else if (character.isLower())
                    ++lower;
            }
            if (upper >= 3 && lower == 1)
                text = text.toUpper();
        }

        // El modelo CJK pierde a veces el punto final aunque la tinta lo tenga.
        // Solo se añade si la línea es CJK (sin hangul), termina en letra y el
        // recorte enseña una mota separada al final.
        if (containsCjk(text) && !containsHangul(text) && !text.isEmpty()
            && text.back().isLetter()) {
            const QChar sign = trailingCjkSign(ocrCrop);
            if (!sign.isNull())
                text.append(sign);
        }
        // El relleno de color engorda el punto final y el modelo lo lee como
        // «！»; si la tinta del último trazo es una mota baja, es «。».
        if (containsCjk(text) && !containsHangul(text)
            && (text.endsWith(QChar(0xFF01)) || text.endsWith(QLatin1Char('!')))
            && trailingInkIsSmallDot(ocrCrop))
            text.back() = QChar(0x3002);

        // Una columna girada solo se acepta si el texto la confirma. En una
        // página latina el detector girado también devuelve franjas del dibujo,
        // y esas franjas tapaban el texto horizontal que había dentro.
        if (vertical && !containsCjk(text) && recognition.confidence < 0.8)
            continue;

        // Un solo signo de puntuación es una mancha del dibujo, no un rótulo:
        // sin letra ni cifra no hay nada que traducir.
        const int letters = countLetters(text);
        const int digits = countDigits(text);
        if (letters + digits == 0 && text.size() <= 1)
            continue;
        // Una letra suelta («I», «n», «A», «I•»): el punto o signo que la
        // acompaña no la convierte en texto. Es un fragmento del dibujo o de la
        // firma, y una sola letra no permite reconocer una tipografía. En CJK y
        // hangul sí es una frase corta válida («何？», «왜??»): se conserva si
        // lleva un signo además de la letra.
        const bool singleCjkWithSign = letters == 1 && digits == 0 && containsCjk(text)
            && text.size() > 1;
        if (letters == 1 && digits == 0 && !singleCjkWithSign)
            continue;
        // Una cifra suelta («0», «4.») solo cuenta como texto si el modelo
        // está seguro: el icono de una firma o una marca del dibujo salen con
        // confianza baja (41-67 %), mientras que un número real (el «1» de
        // una portada) sale al 99 %. Los emoticonos («<3») no son una cifra
        // suelta y se conservan.
        if (digits == 1 && letters == 0 && recognition.confidence < 0.8)
            continue;
        // Marca diminuta de dos caracteres («cY»): ruido del dibujo. Los
        // rótulos pequeños de verdad (cuerpo 17-20 px) tienen más letras.
        // Dos cifras seguras («60») son un número real, no una marca.
        const bool smallTwoDigits = letters == 0 && digits == 2
            && recognition.confidence >= 0.9 && cropRect.height() <= 22;
        if (letters + digits <= 2 && cropRect.height() <= 18 && cropRect.width() <= 48
            && !smallTwoDigits)
            continue;

        // Otras lecturas de la misma línea para que el usuario elija. Solo se
        // calculan si se pidió más de una opción: cada una cuesta una pasada
        // más de reconocimiento por línea.
        QStringList alternatives;
        if (request.alternatives > 1 && reading.engine) {
            const QVector<Recognition> more = reading.engine->recognizeAlternatives(
                ocrCrop, reading.height, request.alternatives + 1);
            for (const Recognition &candidate : more) {
                if (alternatives.size() >= request.alternatives - 1)
                    break;
                if (!candidate.ok || candidate.confidence < kMinimumConfidence)
                    continue;
                QString candidateText = candidate.text.simplified();
                if (candidateText.isEmpty() || candidateText == text)
                    continue;
                if (request.language.startsWith(QLatin1String("ko"))
                    || request.language.startsWith(QLatin1String("ru")))
                    candidateText = normalizeScriptPunctuation(candidateText);
                candidateText = fixShapeDigits(candidateText);
                if (candidateText == text || alternatives.contains(candidateText))
                    continue;
                if (countLetters(candidateText) + countDigits(candidateText) < 2
                    && candidate.confidence < 0.5)
                    continue;
                alternatives.append(candidateText);
            }
        }

        DetectedRegion region;
        region.rect = QRectF(cropRect).intersected(QRectF(imageBounds));
        // El polígono sigue la inclinación y la tinta real de la línea: una
        // caja recta sobre texto ladeado deja esquinas fuera del globo y pisa
        // la línea vecina.
        QRectF fittedBounds;
        const QPolygonF fitted = vertical
                                     ? QPolygonF()
                                     : fittedLineQuad(request.image, targets.at(boxIndex).rect,
                                                      tilt, &fittedBounds);
        if (!fitted.isEmpty() && fittedBounds.isValid()) {
            region.polygon = fitted;
            region.rect = fittedBounds;
        } else {
            region.polygon = tiltedPolygon(region.rect, vertical ? 0.0 : tilt);
        }
        region.text = text;
        region.alternatives = alternatives;
        region.confidence = recognition.confidence;
        region.vertical = vertical;
        response.regions.append(region);
        addPhase(postprocessMs);
    }

    // Una región que cae casi entera dentro de otra mayor es la misma lectura
    // del mismo sitio. Se queda la mayor, que lleva el texto completo.
    for (int i = response.regions.size() - 1; i >= 0; --i) {
        const QRectF inner = response.regions.at(i).rect;
        const double innerArea = inner.width() * inner.height();
        for (int j = 0; j < response.regions.size(); ++j) {
            if (i == j)
                continue;
            const QRectF outer = response.regions.at(j).rect;
            const QRectF shared = outer.intersected(inner);
            if (shared.isEmpty())
                continue;
            const double sharedArea = shared.width() * shared.height();
            const bool innerVertical = response.regions.at(i).vertical;
            const bool outerVertical = response.regions.at(j).vertical;
            if (sharedArea > innerArea * 0.8
                && outer.width() * outer.height() > innerArea) {
                // Una columna vertical de verdad no se borra por un fragmento
                // horizontal que el detector directo dejó encima; al revés, el
                // fragmento sobra dentro de la columna.
                if (innerVertical && !outerVertical)
                    continue;
                // Un número suelto («60») dentro de la caja de un SFX vertical
                // no es un trozo de la columna: es un dato aparte y se queda.
                if (!innerVertical && outerVertical
                    && countLetters(response.regions.at(i).text) == 0
                    && countDigits(response.regions.at(i).text) >= 1)
                    continue;
                response.regions.remove(i);
                break;
            }
            if (innerVertical != outerVertical && sharedArea > innerArea * 0.6) {
                if (outerVertical)
                    response.regions.remove(i);
                else
                    response.regions.remove(j);
                break;
            }
            // Dos bloques casi iguales sobre el mismo texto: se queda el que
            // trae más texto (más letras y palabras separadas).
            const QRectF other = response.regions.at(j).rect;
            const double otherArea = other.width() * other.height();
            const double smaller = std::min(innerArea, otherArea);
            if (smaller > 0.0 && sharedArea > smaller * 0.6) {
                const DetectedRegion &kept = response.regions.at(i);
                const DetectedRegion &rival = response.regions.at(j);
                QString compactKept = kept.text;
                compactKept.remove(QLatin1Char(' '));
                QString compactRival = rival.text;
                compactRival.remove(QLatin1Char(' '));
                // Solo son la misma lectura si el texto coincide. Dos líneas
                // distintas de un mismo cartel se solapan y no deben sobrar.
                if (!compactKept.contains(compactRival)
                    && !compactRival.contains(compactKept))
                    continue;
                const int keptLetters = countLetters(kept.text);
                const int rivalLetters = countLetters(rival.text);
                const bool keptWorse = keptLetters < rivalLetters
                                       || (keptLetters == rivalLetters
                                           && kept.text.count(QLatin1Char(' '))
                                                  < rival.text.count(QLatin1Char(' ')));
                if (keptWorse) {
                    response.regions.remove(i);
                    break;
                }
            }
        }
    }

    response.ok = true;
    if (discarded > 0) {
        response.warnings.append(
            tr("%n región(es) descartada(s) por no obtener texto fiable.", "", discarded));
    }
    // Orden de lectura en una página de columnas: de derecha a izquierda y, en
    // la misma columna, de arriba abajo. En una página horizontal no se toca.
    {
        int verticalCount = 0;
        for (const DetectedRegion &region : response.regions)
            verticalCount += region.vertical ? 1 : 0;
        if (verticalCount * 10 >= response.regions.size() * 6) {
            std::stable_sort(response.regions.begin(), response.regions.end(),
                             [](const DetectedRegion &a, const DetectedRegion &b) {
                                 // Tolerancia proporcional al ancho de la columna:
                                 // dos columnas juntas (14-20 px) se distinguen a
                                 // pocos píxeles; con 20 fijos salían desordenadas.
                                 const double tolerance = std::max(
                                     2.0, std::min(a.rect.width(), b.rect.width()) * 0.5);
                                 if (std::abs(a.rect.left() - b.rect.left()) > tolerance)
                                     return a.rect.left() > b.rect.left();
                                 return a.rect.top() < b.rect.top();
                             });
        }
    }

    if (response.regions.isEmpty()) {
        response.warnings.append(
            tr("El modelo no reconoció texto con confianza suficiente en esta imagen."));
    }

    response.metrics.loadMs = loadMs;
    response.metrics.detectMs = detectMs;
    response.metrics.preprocessMs = preprocessMs;
    response.metrics.inferenceMs = inferenceMs;
    response.metrics.postprocessMs = postprocessMs;
    response.metrics.totalMs = totalTimer.elapsed();
    if (qEnvironmentVariableIsSet("ET_OCR_STATS"))
        fprintf(stdout,
                "OCR_STATS carga=%lld deteccion=%lld prep=%lld inferencia=%lld post=%lld "
                "total=%lld objetivos=%d validos=%d descartados=%d regiones=%d\n",
                static_cast<long long>(loadMs), static_cast<long long>(detectMs),
                static_cast<long long>(preprocessMs), static_cast<long long>(inferenceMs),
                static_cast<long long>(postprocessMs),
                static_cast<long long>(response.metrics.totalMs),
                static_cast<int>(targets.size()), pendingLines, discarded,
                static_cast<int>(response.regions.size()));
    {
        QMutexLocker locker(&m_cacheMutex);
        m_cache.insert(key, new OcrResponse(response), 1);
    }
    return response;
}

} // namespace et
