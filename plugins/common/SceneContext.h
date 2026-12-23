#pragma once

#include "core/PluginInterfaces.h"

#include <QStringList>
#include <QVector>

namespace et {
namespace freetranslate {

/// Frases anteriores que se envían como contexto de un grupo de líneas.
/// Se queda con las más cercanas: como mucho `kMaxContextLines` frases y
/// `kMaxContextChars` caracteres, para no inflar la petición.
constexpr int kMaxContextLines = 6;
constexpr int kMaxContextChars = 1200;

inline QStringList sceneContext(const TranslationRequest &request,
                                const QStringList &earlierTexts)
{
    QStringList lines;
    const QStringList contextLines = request.context.split(QLatin1Char('\n'));
    for (const QString &line : contextLines) {
        const QString text = line.trimmed();
        if (!text.isEmpty())
            lines.append(text);
    }
    for (const QString &line : earlierTexts) {
        const QString text = line.trimmed();
        if (!text.isEmpty())
            lines.append(text);
    }
    while (lines.size() > kMaxContextLines)
        lines.removeFirst();
    int characters = 0;
    for (const QString &line : lines)
        characters += line.size() + 1;
    while (lines.size() > 1 && characters > kMaxContextChars) {
        characters -= lines.first().size() + 1;
        lines.removeFirst();
    }
    return lines;
}

/// Junta las frases de un grupo en un solo texto con saltos de línea: el motor
/// las traduce como una escena y después se reparte una línea por frase.
inline QString joinTexts(const QStringList &texts)
{
    return texts.join(QLatin1Char('\n'));
}

/// Un bloque de una sola palabra sin puntuación final es parte de la frase que
/// sigue: así «BEST», «BIRTHDAY» y «EVER!» se traducen juntos, como un rótulo
/// grande partido en palabras.
inline bool continuesSentence(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return false;
    const QChar last = trimmed.at(trimmed.size() - 1);
    if (QStringLiteral(".!?:;,").contains(last) || last == QChar(0x2026))
        return false;
    return trimmed.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts).size() == 1;
}

/// Agrupa los bloques consecutivos que forman una sola frase. Devuelve pares
/// (primer bloque, cuántos bloques).
inline QVector<QPair<int, int>> sentenceGroups(const QStringList &texts)
{
    QVector<QPair<int, int>> groups;
    int start = 0;
    for (int i = 0; i < texts.size(); ++i) {
        if (i + 1 == texts.size() || !continuesSentence(texts.at(i))) {
            groups.append({start, i - start + 1});
            start = i + 1;
        }
    }
    return groups;
}

/// Texto de cada frase: los bloques de una misma frase se unen con espacios.
inline QStringList sentenceTexts(const QStringList &texts)
{
    QStringList units;
    const auto groups = sentenceGroups(texts);
    for (const auto &group : groups) {
        QStringList parts;
        for (int i = 0; i < group.second; ++i)
            parts.append(texts.at(group.first + i).trimmed());
        units.append(parts.join(QLatin1Char(' ')));
    }
    return units;
}

/// Reparte la traducción de una frase entre sus bloques, en proporción a las
/// palabras de cada uno. Falla si la traducción tiene menos palabras que
/// bloques.
inline bool distributeTranslation(const QString &translated, const QStringList &blockTexts,
                                  QStringList *out)
{
    if (blockTexts.size() == 1) {
        out->append(translated);
        return true;
    }
    const QStringList words = translated.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (words.size() < blockTexts.size())
        return false;
    QVector<int> counts;
    int total = 0;
    for (const QString &text : blockTexts) {
        const int count = qMax(1, static_cast<int>(
                                      text.simplified()
                                          .split(QLatin1Char(' '), Qt::SkipEmptyParts)
                                          .size()));
        counts.append(count);
        total += count;
    }
    int assigned = 0;
    int consumed = 0;
    for (int i = 0; i < counts.size(); ++i) {
        consumed += counts.at(i);
        int limit = words.size();
        if (i + 1 < counts.size()) {
            const int proportional = qRound(double(consumed) * words.size() / total);
            const int minimum = assigned + 1;
            const int maximum = words.size() - (counts.size() - i - 1);
            limit = qBound(minimum, proportional, maximum);
        }
        out->append(words.mid(assigned, limit - assigned).join(QLatin1Char(' ')));
        assigned = limit;
    }
    return true;
}

/// Reparte las líneas traducidas (una por frase) entre los bloques originales.
inline bool distributeSceneLines(const QStringList &unitLines, const QStringList &texts,
                                 QStringList *out)
{
    const auto groups = sentenceGroups(texts);
    if (unitLines.size() != groups.size())
        return false;
    out->clear();
    for (int g = 0; g < groups.size(); ++g) {
        const auto &group = groups.at(g);
        if (!distributeTranslation(unitLines.at(g), texts.mid(group.first, group.second), out))
            return false;
    }
    return true;
}

/// Texto que ve el motor cuando no tiene campo de contexto: las frases
/// anteriores delante, una por línea, y después el texto que se traduce.
inline QString withContext(const QStringList &contextLines, const QString &text)
{
    if (contextLines.isEmpty())
        return text;
    return contextLines.join(QLatin1Char('\n')) + QLatin1Char('\n') + text;
}

/// Separa la respuesta en líneas, descarta las de contexto y devuelve una
/// traducción por frase. Falla si el motor no conservó una línea por frase.
inline bool splitTranslatedLines(const QString &translated, int contextCount,
                                 int expectedCount, QStringList *out)
{
    QStringList lines = translated.split(QLatin1Char('\n'));
    for (QString &line : lines) {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
    }
    if (lines.size() != contextCount + expectedCount)
        return false;
    *out = lines.mid(contextCount);
    return true;
}

} // namespace freetranslate
} // namespace et
