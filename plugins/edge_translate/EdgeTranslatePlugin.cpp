#include "EdgeTranslatePlugin.h"

#include "../common/FreeTranslateHttp.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QUrlQuery>

namespace et {
namespace {

constexpr int kBatchItems = 10;
constexpr int kTimeoutMs = 30000;

/// El servicio usa los códigos de Microsoft: el chino es zh-Hans.
QString edgeLanguage(const QString &code)
{
    if (code.startsWith(QLatin1String("zh")))
        return QStringLiteral("zh-Hans");
    return code;
}

} // namespace

QStringList EdgeTranslatePlugin::languages() const
{
    return {QStringLiteral("auto"), QStringLiteral("en"), QStringLiteral("es"),
            QStringLiteral("fr"),  QStringLiteral("de"), QStringLiteral("it"),
            QStringLiteral("pt"),  QStringLiteral("ja"), QStringLiteral("zh"),
            QStringLiteral("ko"),  QStringLiteral("ru")};
}

TranslationResponse EdgeTranslatePlugin::translate(const TranslationRequest &request)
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
                        ? QStringLiteral("https://edge.microsoft.com/translate/translatetext")
                        : configured);
    const bool automatic = request.sourceLanguage.isEmpty()
                           || request.sourceLanguage == QLatin1String("auto");

    const auto translateChunk = [&](const QStringList &texts, QStringList *out, QString *error) {
        QUrl url = base;
        QUrlQuery query;
        // Origen vacío: el servicio detecta el idioma solo.
        query.addQueryItem(QStringLiteral("from"),
                           automatic ? QString() : edgeLanguage(request.sourceLanguage));
        query.addQueryItem(QStringLiteral("to"), edgeLanguage(request.targetLanguage));
        query.addQueryItem(QStringLiteral("isEnterpriseClient"), QStringLiteral("false"));
        url.setQuery(query);

        QJsonArray batch;
        for (const QString &text : texts)
            batch.append(text);
        const QByteArray body = QJsonDocument(batch).toJson(QJsonDocument::Compact);

        int status = 0;
        const QByteArray data = freetranslate::request(
            url, false, body,
            {{QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")}},
            kTimeoutMs, &status);
        const QJsonArray root = QJsonDocument::fromJson(data).array();
        if (data.isEmpty() || root.size() != texts.size()) {
            *error = tr("Microsoft no respondió o devolvió %1 bloques para %2 frases.")
                         .arg(root.size())
                         .arg(texts.size());
            if (data.isEmpty())
                *error = tr("Microsoft no respondió (HTTP %1).").arg(status);
            return false;
        }
        for (const QJsonValue &item : root) {
            const QJsonArray translations = item.toObject().value(QStringLiteral("translations")).toArray();
            if (translations.isEmpty()) {
                *error = tr("Respuesta inesperada de Microsoft: %1")
                             .arg(freetranslate::bodySummary(data));
                return false;
            }
            out->append(translations.first().toObject().value(QStringLiteral("text")).toString());
        }
        return true;
    };

    int completed = 0;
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

        QStringList translated;
        QString error;
        if (!translateChunk(texts, &translated, &error)) {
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
        completed = end;
    }

    response.ok = !response.translations.isEmpty();
    if (!response.ok)
        response.error = tr("Microsoft no devolvió ninguna traducción.");
    return response;
}

} // namespace et
