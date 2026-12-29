#include "core/Types.h"

#include <QJsonArray>
#include <QJsonValue>
#include <algorithm>
#include <cmath>

namespace et {
namespace {

/// Cuadrilátero o rectángulo cerrado de cinco puntos. Un contorno con más
/// vértices (bloque en escalones) no tiene una inclinación única que leer.
bool isQuadShape(const QPolygonF &polygon)
{
    return polygon.size() == 4
           || (polygon.size() == 5 && polygon.first() == polygon.last());
}

} // namespace

QString blockStatusToString(BlockStatus status)
{
    switch (status) {
    case BlockStatus::Reviewed:
        return QStringLiteral("reviewed");
    case BlockStatus::Skipped:
        return QStringLiteral("skipped");
    case BlockStatus::Pending:
        break;
    }
    return QStringLiteral("pending");
}

BlockStatus blockStatusFromString(const QString &value)
{
    if (value == QLatin1String("reviewed"))
        return BlockStatus::Reviewed;
    if (value == QLatin1String("skipped"))
        return BlockStatus::Skipped;
    return BlockStatus::Pending;
}

QJsonObject FontCandidate::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("family"), family);
    object.insert(QStringLiteral("sourceUrl"), sourceUrl);
    object.insert(QStringLiteral("licenseNote"), licenseNote);
    object.insert(QStringLiteral("score"), score);
    object.insert(QStringLiteral("reliable"), reliable);
    return object;
}

FontCandidate FontCandidate::fromJson(const QJsonObject &object)
{
    FontCandidate candidate;
    candidate.family = object.value(QStringLiteral("family")).toString();
    candidate.sourceUrl = object.value(QStringLiteral("sourceUrl")).toString();
    candidate.licenseNote = object.value(QStringLiteral("licenseNote")).toString();
    candidate.score = object.value(QStringLiteral("score")).toDouble();
    candidate.reliable = object.value(QStringLiteral("reliable")).toBool(true);
    return candidate;
}

QJsonObject TextBlock::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("x"), rect.x());
    object.insert(QStringLiteral("y"), rect.y());
    object.insert(QStringLiteral("width"), rect.width());
    object.insert(QStringLiteral("height"), rect.height());

    if (!polygon.isEmpty()) {
        QJsonArray points;
        for (const QPointF &point : polygon) {
            QJsonArray pair;
            pair.append(point.x());
            pair.append(point.y());
            points.append(pair);
        }
        object.insert(QStringLiteral("polygon"), points);
    }

    object.insert(QStringLiteral("ocrText"), ocrText);
    QJsonArray alternativesArray;
    for (const QString &alternative : alternatives)
        alternativesArray.append(alternative);
    object.insert(QStringLiteral("alternatives"), alternativesArray);
    object.insert(QStringLiteral("text"), text);
    object.insert(QStringLiteral("translation"), translation);
    object.insert(QStringLiteral("suggestedTranslation"), suggestedTranslation);
    object.insert(QStringLiteral("confidence"), confidence);
    object.insert(QStringLiteral("vertical"), vertical);
    object.insert(QStringLiteral("scene"), scene);
    object.insert(QStringLiteral("status"), blockStatusToString(status));
    object.insert(QStringLiteral("engine"), engine);

    QJsonArray fontsArray;
    for (const FontCandidate &candidate : fonts)
        fontsArray.append(candidate.toJson());
    object.insert(QStringLiteral("fonts"), fontsArray);

    object.insert(QStringLiteral("textEdited"), textEdited);
    object.insert(QStringLiteral("translationEdited"), translationEdited);
    object.insert(QStringLiteral("geometryEdited"), geometryEdited);
    object.insert(QStringLiteral("revision"), static_cast<double>(revision));
    return object;
}

TextBlock TextBlock::fromJson(const QJsonObject &object)
{
    TextBlock block;
    block.id = object.value(QStringLiteral("id")).toString();
    block.rect = QRectF(object.value(QStringLiteral("x")).toDouble(),
                        object.value(QStringLiteral("y")).toDouble(),
                        object.value(QStringLiteral("width")).toDouble(),
                        object.value(QStringLiteral("height")).toDouble());

    const QJsonArray points = object.value(QStringLiteral("polygon")).toArray();
    for (const QJsonValue &value : points) {
        const QJsonArray pair = value.toArray();
        if (pair.size() == 2)
            block.polygon.append(QPointF(pair.at(0).toDouble(), pair.at(1).toDouble()));
    }

    block.ocrText = object.value(QStringLiteral("ocrText")).toString();
    const QJsonArray alternativesArray = object.value(QStringLiteral("alternatives")).toArray();
    for (const QJsonValue &value : alternativesArray) {
        const QString alternative = value.toString();
        if (!alternative.isEmpty())
            block.alternatives.append(alternative);
    }
    block.text = object.value(QStringLiteral("text")).toString();
    block.translation = object.value(QStringLiteral("translation")).toString();
    block.suggestedTranslation = object.value(QStringLiteral("suggestedTranslation")).toString();
    block.confidence = object.value(QStringLiteral("confidence")).toDouble(-1.0);
    block.vertical = object.value(QStringLiteral("vertical")).toBool(false);
    block.scene = std::max(1, object.value(QStringLiteral("scene")).toInt(1));
    block.status = blockStatusFromString(object.value(QStringLiteral("status")).toString());
    block.engine = object.value(QStringLiteral("engine")).toString();

    const QJsonArray fontsArray = object.value(QStringLiteral("fonts")).toArray();
    for (const QJsonValue &value : fontsArray)
        block.fonts.append(FontCandidate::fromJson(value.toObject()));

    block.textEdited = object.value(QStringLiteral("textEdited")).toBool();
    block.translationEdited = object.value(QStringLiteral("translationEdited")).toBool();
    block.geometryEdited = object.value(QStringLiteral("geometryEdited")).toBool();
    block.revision = static_cast<quint64>(object.value(QStringLiteral("revision")).toDouble());
    return block;
}

double intersectionOverUnion(const QRectF &a, const QRectF &b)
{
    const QRectF intersection = a.intersected(b);
    if (intersection.isEmpty())
        return 0.0;
    const double intersectionArea = intersection.width() * intersection.height();
    const double unionArea = a.width() * a.height() + b.width() * b.height() - intersectionArea;
    if (unionArea <= 0.0)
        return 0.0;
    return intersectionArea / unionArea;
}

QPolygonF rectToPolygon(const QRectF &rect)
{
    return QPolygonF(rect);
}

double polygonAngleDegrees(const QPolygonF &polygon)
{
    if (polygon.size() < 2)
        return 0.0;
    if (polygon.size() >= 4 && !isQuadShape(polygon))
        return 0.0;
    const int count = std::min(4, static_cast<int>(polygon.size()));
    auto edgeAngle = [&polygon](int from, int to) {
        const QPointF edge = polygon.at(to) - polygon.at(from);
        if (std::hypot(edge.x(), edge.y()) < 0.01)
            return 0.0;
        double angle = std::atan2(edge.y(), edge.x()) * 180.0 / M_PI;
        while (angle > 90.0)
            angle -= 180.0;
        while (angle <= -90.0)
            angle += 180.0;
        return angle;
    };
    if (count == 4) {
        const QPointF top = polygon.at(1) - polygon.at(0);
        const QPointF bottom = polygon.at(2) - polygon.at(3);
        // El lado superior manda; si el polígono es muy alto, el inferior sirve
        // de respaldo. Ambos apuntan de izquierda a derecha.
        if (std::abs(top.x()) >= std::abs(top.y()) && std::hypot(top.x(), top.y()) >= 0.01)
            return edgeAngle(0, 1);
        if (std::abs(bottom.x()) >= std::abs(bottom.y()) && std::hypot(bottom.x(), bottom.y()) >= 0.01)
            return edgeAngle(3, 2);
    }
    // Polígono arbitrario: el lado más largo que no sea casi vertical decide.
    double bestLength = -1.0;
    double bestAngle = 0.0;
    for (int i = 0; i < count; ++i) {
        const QPointF edge = polygon.at((i + 1) % count) - polygon.at(i);
        const double length = std::hypot(edge.x(), edge.y());
        if (length > bestLength) {
            bestLength = length;
            bestAngle = edgeAngle(i, (i + 1) % count);
        }
    }
    return bestLength > 0.01 ? bestAngle : 0.0;
}

QPolygonF orientedQuad(const QPointF &center, double width, double height,
                       double angleDegrees)
{
    const double radians = angleDegrees * M_PI / 180.0;
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    const double halfWidth = width / 2.0;
    const double halfHeight = height / 2.0;
    const QPointF local[4] = {
        {-halfWidth, -halfHeight}, {halfWidth, -halfHeight},
        {halfWidth, halfHeight},   {-halfWidth, halfHeight},
    };
    QPolygonF quad;
    quad.reserve(4);
    for (const QPointF &point : local) {
        quad << QPointF(center.x() + point.x() * c - point.y() * s,
                        center.y() + point.x() * s + point.y() * c);
    }
    return quad;
}

QPolygonF orientedRectPolygon(const QRectF &rect, double angleDegrees)
{
    const QRectF normalized = rect.normalized();
    if (std::abs(angleDegrees) < 0.05)
        return rectToPolygon(normalized);
    return orientedQuad(normalized.center(), normalized.width(), normalized.height(),
                        angleDegrees);
}

OrientedBox orientedBox(const QRectF &fallbackRect, const QPolygonF &polygon)
{
    OrientedBox box;
    const QRectF rect = fallbackRect.normalized();
    if (polygon.size() < 4 || !isQuadShape(polygon)) {
        box.center = rect.center();
        box.width = rect.width();
        box.height = rect.height();
        box.angle = 0.0;
        return box;
    }
    const double angle = polygonAngleDegrees(polygon);
    const double radians = angle * M_PI / 180.0;
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    const QPointF u(c, s);
    const QPointF v(-s, c);
    double minU = 1e300;
    double maxU = -1e300;
    double minV = 1e300;
    double maxV = -1e300;
    for (int i = 0; i < 4; ++i) {
        const QPointF point = polygon.at(i);
        const double pu = point.x() * u.x() + point.y() * u.y();
        const double pv = point.x() * v.x() + point.y() * v.y();
        minU = std::min(minU, pu);
        maxU = std::max(maxU, pu);
        minV = std::min(minV, pv);
        maxV = std::max(maxV, pv);
    }
    const double width = maxU - minU;
    const double height = maxV - minV;
    if (width < 1.0 || height < 1.0) {
        box.center = rect.center();
        box.width = rect.width();
        box.height = rect.height();
        box.angle = angle;
        return box;
    }
    box.center = QPointF(u.x() * (minU + maxU) / 2.0 + v.x() * (minV + maxV) / 2.0,
                         u.y() * (minU + maxU) / 2.0 + v.y() * (minV + maxV) / 2.0);
    box.width = width;
    box.height = height;
    box.angle = angle;
    return box;
}

} // namespace et
