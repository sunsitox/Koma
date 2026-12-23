#include "OnnxOcrPlugin.h"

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
#include <vector>

namespace et {
namespace {

constexpr double kMinimumConfidence = 0.35;

/// Se incrementa cuando cambia el pipeline (baldosas, umbrales, heurísticas de
/// espacios): invalida las entradas de caché guardadas por una versión anterior.
constexpr int kPipelineVersion = 15;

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
        padX = padY = std::clamp(std::max(4, box.height()), 4, 240);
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
    // Si se ignoró una raya vertical, también se quita del recorte: el modelo
    // la leía como un corchete delante del texto ("[lettering").
    if (ignored > 0) {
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
    const int threshold = otsuThreshold(gray);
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
    const int minimumInk = std::max(2, gray.width() / 40);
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
    const int center = std::clamp(box.center().x() - window.left(), 0, crop.width() - 1);
    int bestStart = -1;
    int bestEnd = -1;
    int bestDistance = crop.width() + 1;
    for (int x = 0; x < crop.width();) {
        if (ink.at(x) < 2) {
            ++x;
            continue;
        }
        const int start = x;
        while (x < crop.width() && ink.at(x) >= 2)
            ++x;
        const int end = x - 1;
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

QVector<WordSegment> splitWords(const QImage &crop)
{
    QVector<WordSegment> segments;
    if (crop.isNull() || crop.width() < 8 || crop.height() < 8)
        return segments;

    const QImage gray = crop.convertToFormat(QImage::Format_Grayscale8);
    const int width = gray.width();
    const int height = gray.height();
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
    if (inkBottom < inkTop)
        return segments;

    const int inkHeight = inkBottom - inkTop + 1;
    // Medido en las muestras: el hueco de letra ronda 0,15 de la altura de tinta
    // y el de palabra 0,3-0,5. Por debajo de 0,28 no se separa, para no partir
    // palabras con letra espaciada.
    const int minimumWordGap = std::max(2, static_cast<int>(std::lround(inkHeight * 0.28)));

    int firstInk = -1;
    int lastInk = -1;
    for (int x = 0; x < width; ++x) {
        if (columnInk[static_cast<size_t>(x)] > 0) {
            if (firstInk < 0)
                firstInk = x;
            lastInk = x;
        }
    }
    if (firstInk < 0 || lastInk - firstInk < 8)
        return segments;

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

} // namespace

OnnxOcrPlugin::OnnxOcrPlugin()
{
    const QString directory = QCoreApplication::applicationDirPath() + QStringLiteral("/models");
    // Modelo CJK de PP-OCRv5: chino, japonés (kana y kanji) y texto girado. Su
    // exportación no lleva el diccionario en los metadatos, así que se carga
    // aparte. Sin él queda el chino de PP-OCRv4, que no tiene kana.
    const QString cjkModel = directory + QStringLiteral("/cjk_rec.onnx");
    const QString cjkDict = directory + QStringLiteral("/ppocrv5_dict.txt");
    if (QFile::exists(cjkModel) && QFile::exists(cjkDict))
        m_recognizer.setPaths(QString(), cjkModel, cjkDict);
    else
        m_recognizer.setPaths(QString(), directory + QStringLiteral("/rec.onnx"), QString());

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
    if (QFile::exists(directory + QStringLiteral("/cjk_rec.onnx"))
        || QFile::exists(directory + QStringLiteral("/rec.onnx"))) {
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
        const bool suspicious = !reading.recognition.ok
            || reading.recognition.confidence < 0.9 || baseHasDigits || cjkLookalike
            || sparseReading || (latinBase && baseLetters >= 5);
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
                const double minimum = (koreanEngine || baseHasDigits || sparseReading)
                    ? best - 0.1 : (cyrillicSwap ? best - 0.03 : best + 0.05);
                if (candidate.confidence < minimum)
                    continue;
                reading.recognition = candidate;
                reading.engine = attempt.engine;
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
    QVector<double> boxAngles;
    QVector<QRectF> boxes = m_detector.detect(request.image, &boxAngles);
    mergeSameLineBoxes(&boxes, &boxAngles);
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
    if (rotatedNeeded)
        rotated = m_detector.detectRotated(request.image);

    QVector<QRectF> columns;
    for (const QRectF &box : rotated) {
        if (box.height() < box.width() * 1.2)
            continue;
        // Una caja girada cubierta por una línea horizontal no es una columna:
        // es el mismo texto visto al revés.
        double covered = 0.0;
        for (const QRectF &other : boxes) {
            const QRectF shared = other.intersected(box);
            if (!shared.isEmpty())
                covered += shared.width() * shared.height();
        }
        const double area = box.width() * box.height();
        if (area > 0.0 && covered > area * 0.7)
            continue;
        // La caja es más ancha que la columna: se ajusta a la tinta del tramo
        // central para no leer también la columna vecina.
        const QRect tightened = columnCropRect(request.image, box.toAlignedRect());
        if (tightened.height() < 40 || tightened.width() < 8)
            continue;

        for (const QRect &piece : splitColumns(request.image, tightened)) {
            const QRectF rect(piece);
            if (rect.height() < 40.0 || rect.width() < 8.0)
                continue;
            // Una columna de verdad es mucho más alta que ancha. Las franjas
            // casi cuadradas son trozos de dibujo que el giro confunde.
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

            // La misma columna vista dos veces: se une.
            bool duplicate = false;
            for (QRectF &other : columns) {
                const double minArea = std::min(other.width() * other.height(),
                                                rect.width() * rect.height());
                if (minArea > 0.0 && shared / minArea > 0.8) {
                    other = other.united(rect);
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate)
                columns.append(rect);
        }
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
            QImage turned = request.image.copy(cropRect)
                                .transformed(QTransform().rotate(-90), Qt::SmoothTransformation);
            turned = turned.copy(textCropRect(turned, turned.rect()));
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
        QImage turned = request.image.copy(rect).transformed(QTransform().rotate(-90),
                                                             Qt::SmoothTransformation);
        return turned.copy(textCropRect(turned, turned.rect()));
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
        if (!reading.recognition.ok || reading.recognition.confidence < 0.6)
            reading = readEnhanced(line.crop, request.language, reading);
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
        if (!vertical && std::abs(tilt) >= 5.0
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
                const double margin = std::clamp(box.height() * 0.18, 8.0, 40.0);
                const double stripLength = std::max(16.0, length + 2.0 * margin);
                const double stripThickness =
                    std::max(16.0, std::max(0.0, thickness) + 2.0 * margin);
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
        if (!recognition.ok)
            continue;
        if (text.isEmpty() || recognition.confidence < kMinimumConfidence) {
            ++discarded;
            continue;
        }

        // Reconstruye los espacios de una línea latina reconociendo cada palabra.
        // Solo se acepta si al quitar los espacios la unión coincide con la línea
        // completa; así no se inventan separaciones dentro de una palabra. Una
        // palabra reconocida aislada también corrige dígitos que en realidad son
        // letras (la S dibujada como 5, la I como 1).
        if ((!text.contains(QLatin1Char(' ')) || hasConfusableDigits(text))
            && text.size() >= 3 && hasOnlyLatinScript(text)) {
            const QVector<WordSegment> segments = splitWords(ocrCrop);
            addPhase(preprocessMs);
            if (segments.size() >= 2) {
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
                    words.append(wordText);
                }
                addPhase(inferenceMs);
                if (reliable && !words.isEmpty()) {
                    const QString joined = words.join(QLatin1Char(' '));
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
                    if (onlyDigitsFixed || editDistance(compactJoined, compactLine) <= tolerance)
                        text = joined;
                }
            }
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

        // Una columna girada solo se acepta si el texto la confirma. En una
        // página latina el detector girado también devuelve franjas del dibujo,
        // y esas franjas tapaban el texto horizontal que había dentro.
        if (vertical && !containsCjk(text) && recognition.confidence < 0.8)
            continue;

        // Un solo signo de puntuación es una mancha del dibujo, no un rótulo:
        // sin letra ni cifra no hay nada que traducir. Lo mismo vale para una
        // marca suelta con una letra y poca confianza.
        const int meaningful = countLetters(text) + countDigits(text);
        if (meaningful == 0 && text.size() <= 1)
            continue;
        if (meaningful < 2 && recognition.confidence < 0.5)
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
        // El polígono sigue la inclinación de la línea: una caja recta sobre
        // texto ladeado deja esquinas fuera del globo.
        region.polygon = tiltedPolygon(region.rect, vertical ? 0.0 : tilt);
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
            if (sharedArea > innerArea * 0.8
                && outer.width() * outer.height() > innerArea) {
                response.regions.remove(i);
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
                                 if (std::abs(a.rect.left() - b.rect.left()) > 20.0)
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
