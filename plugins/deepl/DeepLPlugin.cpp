#include "DeepLPlugin.h"

#include "../common/FreeTranslateHttp.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace et {
namespace {

constexpr int kBatchItems = 10;
constexpr int kTimeoutMs = 30000;

/// El endpoint `oneshot` usa códigos en minúsculas, estilo IETF: "es", "ja".
QString deepLanguage(const QString &code)
{
    return code.left(2).toLower();
}

} // namespace

QStringList DeepLPlugin::languages() const
{
    return {QStringLiteral("auto"), QStringLiteral("en"), QStringLiteral("es"),
            QStringLiteral("fr"),  QStringLiteral("de"), QStringLiteral("it"),
            QStringLiteral("pt"),  QStringLiteral("ja"), QStringLiteral("zh"),
            QStringLiteral("ko"),  QStringLiteral("ru")};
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

    int completed = 0;
    for (int start = 0; start < request.items.size(); start += kBatchItems) {
        if (!report(completed, request.items.size())) {
            response.cancelled = true;
            response.translations.clear();
            return response;
        }
        const int end = std::min<int>(request.items.size(), start + kBatchItems);

        QJsonArray texts;
        for (int i = start; i < end; ++i)
            texts.append(request.items.at(i).second);

        QJsonObject payload;
        payload.insert(QStringLiteral("text"), texts);
        payload.insert(QStringLiteral("target_lang"), deepLanguage(request.targetLanguage));
        if (!automatic)
            payload.insert(QStringLiteral("source_lang"), deepLanguage(request.sourceLanguage));

        int status = 0;
        const QByteArray data = freetranslate::request(
            url, false, QJsonDocument(payload).toJson(QJsonDocument::Compact),
            {{QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")},
             // DeepL usa esta cadena literal para las llamadas sin cuenta.
             {QByteArrayLiteral("Authorization"), QByteArrayLiteral("None")}},
            kTimeoutMs, &status);

        const QJsonObject object = QJsonDocument::fromJson(data).object();
        const QJsonArray translations = object.value(QStringLiteral("translations")).toArray();
        if (translations.size() != texts.size()) {
            const QString message = object.value(QStringLiteral("message")).toString();
            if (!message.isEmpty()) {
                response.error = tr("DeepL: %1 (HTTP %2)").arg(message).arg(status);
            } else {
                response.error = tr("Respuesta inesperada de DeepL: %1")
                                     .arg(freetranslate::bodySummary(data));
            }
            return response;
        }

        if (request.control && request.control->isCancelled()) {
            response.cancelled = true;
            response.translations.clear();
            return response;
        }
        for (int i = 0; i < translations.size(); ++i) {
            response.translations.insert(
                request.items.at(start + i).first,
                translations.at(i).toObject().value(QStringLiteral("text")).toString());
        }
        completed = end;
    }

    response.ok = !response.translations.isEmpty();
    if (!response.ok)
        response.error = tr("DeepL no devolvió ninguna traducción.");
    return response;
}

} // namespace et
