#include "TxtExporterPlugin.h"

#include <QFileInfo>
#include <QSettings>
#include <QStringList>

namespace et {
namespace {

QString coordinateLine(const QRectF &rect)
{
    return QStringLiteral("X: %1 | Y: %2 | ANCHO: %3 | ALTO: %4")
        .arg(qRound(rect.x()))
        .arg(qRound(rect.y()))
        .arg(qRound(rect.width()))
        .arg(qRound(rect.height()));
}

QString statusLabel(BlockStatus status)
{
    switch (status) {
    case BlockStatus::Reviewed:
        return QObject::tr("Revisado");
    case BlockStatus::Skipped:
        return QObject::tr("Omitido");
    case BlockStatus::Pending:
        break;
    }
    return QObject::tr("Pendiente de revisión");
}

QString indentText(const QString &text)
{
    if (text.trimmed().isEmpty())
        return QObject::tr("(vacío)");
    return text.trimmed();
}

} // namespace

ExportResponse TxtExporterPlugin::build(const ExportRequest &request)
{
    ExportResponse response;
    if (!request.document || !request.document->hasImage()) {
        response.error = tr("No hay ningún documento activo.");
        return response;
    }

    const Document &document = *request.document;
    auto report = [&request](const QString &stage, int step, int total) {
        return !request.control || request.control->reportProgress(stage, step, total);
    };
    auto cancelledResponse = [&response] {
        response.cancelled = true;
        response.ok = false;
        response.data.clear();
        return response;
    };
    if (request.control && request.control->isCancelled())
        return cancelledResponse();

    QStringList lines;

    if (request.options.onlyTranslations) {
        int emitted = 0;
        for (int i = 0; i < document.count(); ++i) {
            if (!report(tr("Preparando TXT"), i, document.count()))
                return cancelledResponse();
            const TextBlock *block = document.blockAt(i);
            if (!block || block->status == BlockStatus::Skipped)
                continue;
            if (!block->hasTranslation())
                continue;
            lines.append(QStringLiteral("[%1]").arg(i + 1, 2, 10, QLatin1Char('0')));
            lines.append(block->translation.trimmed());
            lines.append(QString());
            ++emitted;
        }
        if (emitted == 0) {
            response.error = tr("No hay traducciones para exportar.");
            return response;
        }
    } else {
        lines.append(tr("IMAGEN: %1").arg(document.imageFileName()));
        lines.append(tr("DIMENSIONES: %1 x %2 px")
                         .arg(document.imageSize().width())
                         .arg(document.imageSize().height()));
        lines.append(tr("COORDENADAS: píxeles; origen en la esquina superior izquierda"));
        lines.append(tr("IDIOMAS: %1 -> %2")
                         .arg(document.sourceLanguage(), document.targetLanguage()));
        lines.append(QString());

        for (int i = 0; i < document.count(); ++i) {
            if (!report(tr("Preparando TXT"), i, document.count()))
                return cancelledResponse();
            const TextBlock *block = document.blockAt(i);
            if (!block)
                continue;

            lines.append(QStringLiteral("[BLOQUE %1]").arg(i + 1, 2, 10, QLatin1Char('0')));
            lines.append(coordinateLine(block->rect));
            lines.append(tr("ORIGINAL:"));
            lines.append(indentText(block->text));
            lines.append(tr("TRADUCCIÓN:"));
            lines.append(indentText(block->translation));

            if (!block->fonts.isEmpty()) {
                // Mismo límite que el panel: 5 de fábrica, ajustable hasta 20.
                const int limit = qBound(5, QSettings()
                                                .value(QStringLiteral("fonts/resultLimit"), 5)
                                                .toInt(),
                                         20);
                int shown = 0;
                for (const FontCandidate &candidate : block->fonts) {
                    if (shown >= limit)
                        break;
                    ++shown;
                    lines.append(tr("FUENTE SUGERIDA: %1 (similitud relativa %2%)")
                                     .arg(candidate.family)
                                     .arg(qRound(candidate.score * 100.0)));
                    if (!candidate.sourceUrl.isEmpty())
                        lines.append(tr("  ORIGEN: %1").arg(candidate.sourceUrl));
                    if (!candidate.licenseNote.isEmpty())
                        lines.append(tr("  LICENCIA: %1").arg(candidate.licenseNote));
                }
            } else {
                lines.append(tr("FUENTE SUGERIDA: Sin coincidencia fiable"));
            }

            lines.append(tr("ESTADO: %1").arg(statusLabel(block->status)));
            if (block->confidence >= 0.0) {
                lines.append(tr("CONFIANZA OCR: %1%").arg(qRound(block->confidence * 100.0)));
            }
            lines.append(QString());
        }
    }

    if (!report(tr("Preparando TXT"), document.count(), document.count()))
        return cancelledResponse();

    QString content = lines.join(QStringLiteral("\r\n"));
    if (!content.endsWith(QStringLiteral("\r\n")))
        content.append(QStringLiteral("\r\n"));

    response.ok = true;
    response.data = content.toUtf8();
    const QString base = QFileInfo(document.imagePath()).completeBaseName();
    const QString suffix = request.options.onlyTranslations ? QStringLiteral("_traducciones")
                                                            : QStringLiteral("_informe");
    response.suggestedFileName = base + suffix + QStringLiteral(".txt");
    return response;
}

} // namespace et
