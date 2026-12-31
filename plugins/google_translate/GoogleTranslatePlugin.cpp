#include "GoogleTranslatePlugin.h"

#include "../common/FreeTranslateHttp.h"
#include "../common/SceneContext.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QUrlQuery>

namespace et {
namespace {

/// Frases por petición: el endpoint acepta un texto con saltos de línea y los
/// devuelve en el mismo orden. Grupos pequeños evitan cortes del servidor.
constexpr int kBatchItems = 10;
constexpr int kBatchChars = 1500;
constexpr int kTimeoutMs = 30000;

} // namespace

QStringList GoogleTranslatePlugin::languages() const
{
    // Google no tiene variantes de español: «es» sirve para todos los países.
    return {QStringLiteral("auto"), QStringLiteral("en"), QStringLiteral("es"),
            QStringLiteral("fr"),  QStringLiteral("de"), QStringLiteral("it"),
            QStringLiteral("pt"),  QStringLiteral("ja"), QStringLiteral("zh"),
            QStringLiteral("ko"),  QStringLiteral("ru")};
}

TranslationResponse GoogleTranslatePlugin::translate(const TranslationRequest &request)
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
    const QUrl base(configured.isEmpty()
                        ? QStringLiteral("https://translate.googleapis.com/translate_a/single")
                        : configured);

    // Un texto con saltos de línea devuelve una línea traducida por frase; si
    // el servidor no los conserva, se pide frase por frase. Las frases
    // anteriores de la escena viajan delante y se descartan al leer la
    // respuesta: el motor las usa como contexto de las que sí se traducen.
    const auto translateChunk = [&](const QStringList &texts, const QStringList &contextLines,
                                    QStringList *out, QString *error) {
        QUrl url = base;
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("client"), QStringLiteral("gtx"));
        query.addQueryItem(QStringLiteral("sl"),
                           request.sourceLanguage.isEmpty() ? QStringLiteral("auto")
                                                            : request.sourceLanguage);
        query.addQueryItem(QStringLiteral("tl"), request.targetLanguage);
        query.addQueryItem(QStringLiteral("dt"), QStringLiteral("t"));
        url.setQuery(query);

        const QStringList units = freetranslate::sentenceTexts(texts);
        QStringList payload = contextLines;
        payload.append(units);
        const QByteArray body = QByteArrayLiteral("q=")
                                + QUrl::toPercentEncoding(payload.join(QLatin1Char('\n')));
        int status = 0;
        const QByteArray data = freetranslate::request(
            url, false, body,
            {{QByteArrayLiteral("Content-Type"),
              QByteArrayLiteral("application/x-www-form-urlencoded")}},
            kTimeoutMs, &status);
        if (data.isEmpty()) {
            *error = tr("Google no respondió (HTTP %1).").arg(status);
            return false;
        }

        const QJsonArray root = QJsonDocument::fromJson(data).array();
        if (root.isEmpty() || !root.at(0).isArray()) {
            *error = tr("Respuesta inesperada de Google: %1")
                         .arg(freetranslate::bodySummary(data));
            return false;
        }
        QString translated;
        for (const QJsonValue &segment : root.at(0).toArray()) {
            const QJsonArray parts = segment.toArray();
            if (!parts.isEmpty())
                translated += parts.at(0).toString();
        }
        const QStringList lines = translated.split(QLatin1Char('\n'));
        if (lines.size() != payload.size()) {
            *error = tr("Google devolvió %1 líneas para %2 frases.")
                         .arg(lines.size())
                         .arg(payload.size());
            return false;
        }
        const QStringList unitLines = lines.mid(contextLines.size());
        if (!freetranslate::distributeSceneLines(unitLines, texts, out)) {
            *error = tr("Google no devolvió una línea por frase.");
            return false;
        }
        return true;
    };
    const auto translateWithContext = [&](const QStringList &texts,
                                          const QStringList &contextLines, QStringList *out,
                                          QString *error) {
        if (translateChunk(texts, contextLines, out, error))
            return true;
        // Si el contexto descoloca las líneas, se reintenta sin él.
        return !contextLines.isEmpty() && translateChunk(texts, {}, out, error);
    };

    int completed = 0;
    QStringList sent;
    for (int start = 0; start < request.items.size();) {
        if (!report(completed, request.items.size())) {
            response.cancelled = true;
            response.translations.clear();
            return response;
        }

        QStringList texts;
        int characters = 0;
        int end = start;
        while (end < request.items.size() && texts.size() < kBatchItems) {
            const QString text = request.items.at(end).second;
            if (!texts.isEmpty() && characters + text.size() > kBatchChars)
                break;
            texts.append(text);
            characters += text.size();
            ++end;
        }

        const QStringList contextLines = freetranslate::sceneContext(request, sent);
        QStringList translated;
        QString error;
        bool ok = translateWithContext(texts, contextLines, &translated, &error);
        if (!ok && texts.size() > 1) {
            // Sin soporte de líneas: una frase por petición.
            translated.clear();
            ok = true;
            for (const QString &text : texts) {
                QString singleError;
                QStringList one;
                if (!translateWithContext({text}, contextLines, &one, &singleError)) {
                    ok = false;
                    error = singleError;
                    break;
                }
                translated.append(one.first());
            }
        }
        if (!ok) {
            response.error = error;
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
        start = end;
    }

    response.ok = !response.translations.isEmpty();
    if (!response.ok)
        response.error = tr("Google no devolvió ninguna traducción.");
    return response;
}

} // namespace et
