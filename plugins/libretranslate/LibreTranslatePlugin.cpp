#include "LibreTranslatePlugin.h"

#include "../common/SceneContext.h"

#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

namespace et {
namespace {

constexpr int kTimeoutMs = 30000;

/// Bloques por petición. En una página de cómic son decenas de frases cortas:
/// una petición por bloque tardaba minutos y algunos servidores limitan el
/// número de peticiones por minuto.
constexpr int kBatchSize = 16;

QString normalizeEndpoint(QString endpoint)
{
    endpoint = endpoint.trimmed();
    while (endpoint.endsWith(QLatin1Char('/')))
        endpoint.chop(1);
    return endpoint;
}

} // namespace

QStringList LibreTranslatePlugin::languages() const
{
    // Lista de partida: las variantes dependen del servidor configurado. El
    // código elegido se envía tal cual en «target».
    return {QStringLiteral("auto"), QStringLiteral("en"), QStringLiteral("es"),
            QStringLiteral("fr"),  QStringLiteral("de"), QStringLiteral("it"),
            QStringLiteral("pt"),  QStringLiteral("ja"), QStringLiteral("zh"),
            QStringLiteral("ko"),  QStringLiteral("ru")};
}

QVariantMap LibreTranslatePlugin::defaultConfig() const
{
    QVariantMap config;
    config.insert(QStringLiteral("endpoint"), QStringLiteral("http://localhost:5000"));
    config.insert(QStringLiteral("apiKey"), QString());
    return config;
}

TranslationResponse LibreTranslatePlugin::translate(const TranslationRequest &request)
{
    TranslationResponse response;

    const QString endpoint = normalizeEndpoint(request.config.value(QStringLiteral("endpoint")).toString());
    if (endpoint.isEmpty()) {
        response.error = tr("Configura la dirección del servidor de traducción en Ajustes.");
        return response;
    }
    if (request.targetLanguage.isEmpty() || request.targetLanguage == QLatin1String("auto")) {
        response.error = tr("Elige un idioma de destino distinto de «auto».");
        return response;
    }
    if (request.items.isEmpty()) {
        response.error = tr("No hay textos para traducir.");
        return response;
    }

    auto report = [&request](const QString &stage, int step, int total) {
        return !request.control || request.control->reportProgress(stage, step, total);
    };
    auto cancelledResponse = [&response] {
        response.cancelled = true;
        response.ok = false;
        response.translations.clear();
        return response;
    };
    if (request.control && request.control->isCancelled())
        return cancelledResponse();
    if (!report(tr("Traduciendo"), 0, request.items.size()))
        return cancelledResponse();

    QNetworkAccessManager manager;
    const QUrl url(endpoint + QStringLiteral("/translate"));
    const QString apiKey = request.config.value(QStringLiteral("apiKey")).toString();

    // La escena se manda como un solo texto con saltos de línea: el servidor
    // la traduce entera, con su contexto, y devuelve una línea por frase. Las
    // frases anteriores de la escena van delante y se descartan al leer.
    const auto translateChunk = [&](const QStringList &texts, const QStringList &contextLines,
                                    QStringList *translated, QString *error) {
        const QStringList units = freetranslate::sentenceTexts(texts);
        const QString combined =
            freetranslate::withContext(contextLines, freetranslate::joinTexts(units));
        QJsonObject payload;
        payload.insert(QStringLiteral("q"), combined);
        payload.insert(QStringLiteral("source"),
                       request.sourceLanguage.isEmpty() ? QStringLiteral("auto") : request.sourceLanguage);
        payload.insert(QStringLiteral("target"), request.targetLanguage);
        payload.insert(QStringLiteral("format"), QStringLiteral("text"));
        if (!apiKey.isEmpty())
            payload.insert(QStringLiteral("api_key"), apiKey);

        QNetworkRequest networkRequest(url);
        networkRequest.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));

        QNetworkReply *reply =
            manager.post(networkRequest, QJsonDocument(payload).toJson(QJsonDocument::Compact));

        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        timer.start(kTimeoutMs);
        if (!reply->isFinished())
            loop.exec();

        if (!reply->isFinished()) {
            reply->abort();
            reply->deleteLater();
            *error = tr("El servidor de traducción no respondió a tiempo.");
            return false;
        }

        const QByteArray body = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QNetworkReply::NetworkError networkError = reply->error();
        const QString networkErrorText = reply->errorString();
        reply->deleteLater();

        if (networkError != QNetworkReply::NoError) {
            *error = tr("Error de red al traducir: %1 (HTTP %2)")
                         .arg(networkErrorText.isEmpty() ? tr("sin conexión") : networkErrorText)
                         .arg(status);
            return false;
        }

        const QJsonObject object = QJsonDocument::fromJson(body).object();
        const QJsonValue value = object.value(QStringLiteral("translatedText"));
        QString single;
        if (value.isArray()) {
            const QJsonArray array = value.toArray();
            if (array.size() != 1) {
                *error = tr("El servidor devolvió %1 traducciones para 1 texto.")
                             .arg(array.size());
                return false;
            }
            single = array.at(0).toString();
        } else {
            single = value.toString();
        }
        if (single.isEmpty()) {
            QString detail = object.value(QStringLiteral("error")).toString();
            if (detail.isEmpty())
                detail = QString::fromUtf8(body.left(200));
            *error = tr("Respuesta inesperada del servidor de traducción: %1").arg(detail);
            return false;
        }
        QStringList unitLines;
        if (!freetranslate::splitTranslatedLines(single, contextLines.size(), units.size(),
                                                 &unitLines)
            || !freetranslate::distributeSceneLines(unitLines, texts, translated)) {
            *error = tr("El servidor no devolvió una línea por frase.");
            return false;
        }
        return true;
    };
    const auto translateWithContext = [&](const QStringList &texts,
                                          const QStringList &contextLines, QStringList *out,
                                          QString *error) {
        if (translateChunk(texts, contextLines, out, error))
            return true;
        // Si el texto con contexto descoloca la respuesta, se reintenta sin él.
        if (!contextLines.isEmpty() && translateChunk(texts, {}, out, error))
            return true;
        // Último recurso: una frase por petición.
        if (texts.size() > 1) {
            out->clear();
            for (const QString &text : texts) {
                QStringList one;
                if (!translateChunk({text}, {}, &one, error))
                    return false;
                out->append(one.first());
            }
            return true;
        }
        return false;
    };

    int completed = 0;
    QStringList sent;
    for (int start = 0; start < request.items.size(); start += kBatchSize) {
        if (!report(tr("Traduciendo"), completed, request.items.size()))
            return cancelledResponse();

        const int end = std::min<int>(request.items.size(), start + kBatchSize);
        QStringList texts;
        for (int i = start; i < end; ++i)
            texts.append(request.items.at(i).second);

        const QStringList contextLines = freetranslate::sceneContext(request, sent);
        QStringList translated;
        QString error;
        if (!translateWithContext(texts, contextLines, &translated, &error)) {
            response.error = error;
            return response;
        }

        // La cancelación se atiende al volver de la red: no se aplica nada a
        // medias y se descarta lo ya recibido.
        if (request.control && request.control->isCancelled())
            return cancelledResponse();

        for (int i = 0; i < texts.size(); ++i)
            response.translations.insert(request.items.at(start + i).first, translated.at(i));
        sent.append(texts);
        completed = end;
        if (!report(tr("Traduciendo"), completed, request.items.size()))
            return cancelledResponse();
    }

    response.ok = !response.translations.isEmpty();
    if (!response.ok)
        response.error = tr("El servidor no devolvió ninguna traducción.");
    return response;
}

} // namespace et
