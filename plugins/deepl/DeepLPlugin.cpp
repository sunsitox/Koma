#include "DeepLPlugin.h"

#include "../common/FreeTranslateHttp.h"
#include "../common/SceneContext.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace et {
namespace {

constexpr int kBatchItems = 10;
constexpr int kTimeoutMs = 30000;

/// El endpoint `oneshot` usa códigos en minúsculas, estilo IETF: "es", "ja".
/// En destino se conservan las variantes oficiales de DeepL (es-419, en-us,
/// en-gb, pt-br, pt-pt, zh-hans, zh-hant). En origen DeepL solo admite el
/// código base, así que la variante se reduce a él.
QString deepLanguage(const QString &code, bool target)
{
    const QString lower = code.trimmed().toLower();
    if (lower.isEmpty() || lower == QLatin1String("auto"))
        return QString();
    if (!target) {
        const int dash = lower.indexOf(QLatin1Char('-'));
        return dash >= 0 ? lower.left(dash) : lower;
    }
    if (lower == QLatin1String("en") || lower == QLatin1String("en-us"))
        return QStringLiteral("en-us");
    if (lower == QLatin1String("en-gb"))
        return QStringLiteral("en-gb");
    if (lower == QLatin1String("es") || lower == QLatin1String("es-es"))
        return QStringLiteral("es");
    if (lower == QLatin1String("es-419") || lower == QLatin1String("es-mx"))
        return QStringLiteral("es-419");
    if (lower == QLatin1String("pt") || lower == QLatin1String("pt-br"))
        return QStringLiteral("pt-br");
    if (lower == QLatin1String("pt-pt"))
        return QStringLiteral("pt-pt");
    if (lower == QLatin1String("zh") || lower == QLatin1String("zh-hans")
        || lower == QLatin1String("zh-cn") || lower == QLatin1String("zh-sg"))
        return QStringLiteral("zh-hans");
    if (lower == QLatin1String("zh-hant") || lower == QLatin1String("zh-tw")
        || lower == QLatin1String("zh-hk") || lower == QLatin1String("zh-mo"))
        return QStringLiteral("zh-hant");
    return lower;
}

} // namespace

QStringList DeepLPlugin::languages() const
{
    // Lista oficial de DeepL con sus variantes: español (España) y español
    // latinoamericano (es-419), inglés de EE. UU. y Reino Unido, portugués de
    // Brasil y Portugal, y chino simplificado y tradicional.
    return {QStringLiteral("auto"),    QStringLiteral("en"),
            QStringLiteral("en-GB"),   QStringLiteral("en-US"),
            QStringLiteral("es"),      QStringLiteral("es-419"),
            QStringLiteral("fr"),      QStringLiteral("de"),
            QStringLiteral("it"),      QStringLiteral("pt-BR"),
            QStringLiteral("pt-PT"),   QStringLiteral("ja"),
            QStringLiteral("zh-Hans"), QStringLiteral("zh-Hant"),
            QStringLiteral("ko"),      QStringLiteral("ru"),
            QStringLiteral("ar"),      QStringLiteral("bg"),
            QStringLiteral("cs"),      QStringLiteral("da"),
            QStringLiteral("nl"),      QStringLiteral("et"),
            QStringLiteral("fi"),      QStringLiteral("el"),
            QStringLiteral("he"),      QStringLiteral("hu"),
            QStringLiteral("id"),      QStringLiteral("lv"),
            QStringLiteral("lt"),      QStringLiteral("nb"),
            QStringLiteral("pl"),      QStringLiteral("ro"),
            QStringLiteral("sk"),      QStringLiteral("sl"),
            QStringLiteral("sv"),      QStringLiteral("th"),
            QStringLiteral("tr"),      QStringLiteral("uk"),
            QStringLiteral("vi")};
}

TranslationResponse DeepLPlugin::translate(const TranslationRequest &request)
{
    TranslationResponse response;
    if (request.items.isEmpty()) {
        response.error = tr("No hay textos para traducir.");
        return response;
    }
    if (request.targetLanguage.isEmpty()
        || request.targetLanguage == QLatin1String("auto")) {
        response.error = tr("Elige un idioma de destino distinto de «auto».");
        return response;
    }

    auto report = [&request](int step, int total) {
        return !request.control || request.control->reportProgress(tr("Traduciendo"), step, total);
    };
    if (request.control && request.control->isCancelled()) {
        response.cancelled = true;
        return response;
    }

    const QString configured =
        request.config.value(QStringLiteral("endpoint")).toString().trimmed();
    const QUrl url(configured.isEmpty()
                       ? QStringLiteral("https://oneshot-free.www.deepl.com/v1/translate")
                       : configured);
    const bool automatic = request.sourceLanguage.isEmpty()
                           || request.sourceLanguage == QLatin1String("auto");

    // Envía una lista de textos y devuelve sus traducciones en el mismo orden.
    // `contextLines` va en el campo propio de DeepL: no se traduce ni vuelve.
    const auto sendTexts = [&](const QStringList &payloadTexts, const QStringList &contextLines,
                               QStringList *translated, QString *error) {
        QJsonArray textArray;
        for (const QString &text : payloadTexts)
            textArray.append(text);
        QJsonObject payload;
        payload.insert(QStringLiteral("text"), textArray);
        payload.insert(QStringLiteral("target_lang"), deepLanguage(request.targetLanguage, true));
        if (!automatic)
            payload.insert(QStringLiteral("source_lang"), deepLanguage(request.sourceLanguage, false));
        if (!contextLines.isEmpty())
            payload.insert(QStringLiteral("context"), contextLines.join(QLatin1Char('\n')));

        int status = 0;
        const QByteArray data = freetranslate::request(
            url, false, QJsonDocument(payload).toJson(QJsonDocument::Compact),
            {{QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")},
             // DeepL usa esta cadena literal para las llamadas sin cuenta.
             {QByteArrayLiteral("Authorization"), QByteArrayLiteral("None")}},
            kTimeoutMs, &status);

        const QJsonObject object = QJsonDocument::fromJson(data).object();
        const QJsonArray translations = object.value(QStringLiteral("translations")).toArray();
        if (translations.size() != payloadTexts.size()) {
            const QString message = object.value(QStringLiteral("message")).toString();
            if (!message.isEmpty())
                *error = tr("DeepL: %1 (HTTP %2)").arg(message).arg(status);
            else
                *error = tr("Respuesta inesperada de DeepL: %1")
                             .arg(freetranslate::bodySummary(data));
            return false;
        }
        for (const QJsonValue &translation : translations)
            translated->append(translation.toObject().value(QStringLiteral("text")).toString());
        return true;
    };

    int completed = 0;
    QStringList sent;
    for (int start = 0; start < request.items.size(); start += kBatchItems) {
        if (!report(completed, request.items.size())) {
            response.cancelled = true;
            response.translations.clear();
            return response;
        }
        const int end = std::min<int>(request.items.size(), start + kBatchItems);

        QStringList texts;
        for (int i = start; i < end; ++i)
            texts.append(request.items.at(i).second);

        // Las frases anteriores de la escena van en `context`. Las de este
        // grupo viajan juntas como un solo texto con saltos de línea: DeepL lo
        // traduce como una escena y después se reparte una línea por frase.
        const QStringList contextLines = freetranslate::sceneContext(request, sent);
        const QStringList units = freetranslate::sentenceTexts(texts);
        QStringList translated;
        QString error;
        bool ok = false;
        QStringList joined;
        if (sendTexts({freetranslate::joinTexts(units)}, contextLines, &joined, &error)) {
            QStringList unitLines;
            if (freetranslate::splitTranslatedLines(joined.first(), 0, units.size(), &unitLines)
                && freetranslate::distributeSceneLines(unitLines, texts, &translated)) {
                ok = true;
            } else {
                error.clear();
            }
        }
        if (!ok && texts.size() > 1) {
            // Si el texto junto no vuelve con una línea por frase, se piden
            // las frases separadas.
            QStringList separate;
            QString separateError;
            if (sendTexts(texts, contextLines, &separate, &separateError)) {
                translated = separate;
                ok = true;
            } else {
                error = separateError;
            }
        }
        if (!ok) {
            response.error = error.isEmpty() ? tr("DeepL no devolvió una línea por frase.")
                                             : error;
            return response;
        }

        if (request.control && request.control->isCancelled()) {
            response.cancelled = true;
            response.translations.clear();
            return response;
        }
        for (int i = 0; i < texts.size(); ++i)
            response.translations.insert(request.items.at(start + i).first, translated.at(i));
        sent.append(texts);
        completed = end;
    }

    response.ok = !response.translations.isEmpty();
    if (!response.ok)
        response.error = tr("DeepL no devolvió ninguna traducción.");
    return response;
}

} // namespace et
