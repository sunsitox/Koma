#include "EdgeTranslatePlugin.h"

#include "../common/FreeTranslateHttp.h"
#include "../common/SceneContext.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QUrlQuery>

namespace et {
namespace {

constexpr int kBatchItems = 10;
constexpr int kTimeoutMs = 30000;

/// El servicio usa los códigos de Microsoft: el chino distingue simplificado
/// (zh-Hans) y tradicional (zh-Hant), y las demás variantes regionales se
/// conservan tal cual (es-MX, es-ES, pt-PT, en-GB, fr-CA). «es-ES» lo normaliza
/// el servicio a «es», que es el español de España.
QString edgeLanguage(const QString &code)
{
    const QString lower = code.trimmed().toLower();
    if (lower == QLatin1String("zh") || lower == QLatin1String("zh-cn")
        || lower == QLatin1String("zh-sg") || lower == QLatin1String("zh-hans"))
        return QStringLiteral("zh-Hans");
    if (lower == QLatin1String("zh-tw") || lower == QLatin1String("zh-hk")
        || lower == QLatin1String("zh-mo") || lower == QLatin1String("zh-hant"))
        return QStringLiteral("zh-Hant");
    return code.trimmed();
}

} // namespace

QStringList EdgeTranslatePlugin::languages() const
{
    // Variantes comprobadas contra el servicio: es-ES (España) y es-MX (México)
    // dan resultados distintos; también pt-PT, en-GB, fr-CA y el chino.
    return {QStringLiteral("auto"),  QStringLiteral("en"),      QStringLiteral("en-GB"),
            QStringLiteral("es-ES"),  QStringLiteral("es-MX"),
            QStringLiteral("fr"),    QStringLiteral("fr-CA"),   QStringLiteral("de"),
            QStringLiteral("it"),    QStringLiteral("pt"),      QStringLiteral("pt-PT"),
            QStringLiteral("ja"),    QStringLiteral("zh-Hans"), QStringLiteral("zh-Hant"),
            QStringLiteral("ko"),    QStringLiteral("ru")};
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

    // La escena se manda como un solo texto con saltos de línea: el motor la
    // traduce entera, con su contexto, y devuelve una línea por frase. Las
    // frases anteriores de la escena van delante y se descartan al leer.
    const auto translateChunk = [&](const QStringList &texts, const QStringList &contextLines,
                                    QStringList *out, QString *error) {
        QUrl url = base;
        QUrlQuery query;
        // Origen vacío: el servicio detecta el idioma solo.
        query.addQueryItem(QStringLiteral("from"),
                           automatic ? QString() : edgeLanguage(request.sourceLanguage));
        query.addQueryItem(QStringLiteral("to"), edgeLanguage(request.targetLanguage));
        query.addQueryItem(QStringLiteral("isEnterpriseClient"), QStringLiteral("false"));
        url.setQuery(query);

        const QStringList units = freetranslate::sentenceTexts(texts);
        const QString combined =
            freetranslate::withContext(contextLines, freetranslate::joinTexts(units));
        const QJsonArray batch{combined};
        const QByteArray body = QJsonDocument(batch).toJson(QJsonDocument::Compact);

        int status = 0;
        const QByteArray data = freetranslate::request(
            url, false, body,
            {{QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")}},
            kTimeoutMs, &status);
        const QJsonArray root = QJsonDocument::fromJson(data).array();
        if (data.isEmpty() || root.size() != 1) {
            *error = tr("Microsoft no respondió o devolvió %1 bloques para 1 texto.")
                         .arg(root.size());
            if (data.isEmpty())
                *error = tr("Microsoft no respondió (HTTP %1).").arg(status);
            return false;
        }
        const QJsonArray translations =
            root.at(0).toObject().value(QStringLiteral("translations")).toArray();
        if (translations.isEmpty()) {
            *error = tr("Respuesta inesperada de Microsoft: %1")
                         .arg(freetranslate::bodySummary(data));
            return false;
        }
        QStringList unitLines;
        if (!freetranslate::splitTranslatedLines(
                translations.first().toObject().value(QStringLiteral("text")).toString(),
                contextLines.size(), units.size(), &unitLines)
            || !freetranslate::distributeSceneLines(unitLines, texts, out)) {
            *error = tr("Microsoft no devolvió una línea por frase.");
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

        const QStringList contextLines = freetranslate::sceneContext(request, sent);
        QStringList translated;
        QString error;
        if (!translateWithContext(texts, contextLines, &translated, &error)) {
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
    }

    response.ok = !response.translations.isEmpty();
    if (!response.ok)
        response.error = tr("Microsoft no devolvió ninguna traducción.");
    return response;
}

} // namespace et
