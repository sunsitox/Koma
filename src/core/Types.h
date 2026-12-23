#pragma once

#include <QJsonObject>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

namespace et {

/// Estado de revisión de un bloque de texto.
enum class BlockStatus { Pending, Reviewed, Skipped };

QString blockStatusToString(BlockStatus status);
BlockStatus blockStatusFromString(const QString &value);

/// Fuente candidata devuelta por un IFontMatcher.
///
/// `score` es una similitud relativa entre candidatas, no una probabilidad
/// calibrada: nunca debe presentarse como certeza.
struct FontCandidate {
    QString family;
    QString sourceUrl;
    QString licenseNote;
    double score = 0.0;
    /// false: la similitud no alcanza el umbral y solo es una aproximación.
    bool reliable = true;

    QJsonObject toJson() const;
    static FontCandidate fromJson(const QJsonObject &object);
};

/// Un bloque de texto de la imagen, con su transcripción y su traducción.
///
/// Convención de coordenadas: píxeles de la imagen original ya orientada,
/// origen en la esquina superior izquierda, X a la derecha e Y hacia abajo.
struct TextBlock {
    QString id;
    QRectF rect;
    QPolygonF polygon;

    QString ocrText;            ///< Texto tal como lo devolvió el motor, sin tocar.
    /// Otras lecturas del OCR para este bloque, de mejor a peor. El usuario
    /// puede aplicar cualquiera como transcripción.
    QStringList alternatives;
    QString text;               ///< Transcripción vigente (editada o no).
    QString translation;        ///< Traducción vigente (editada o no).
    QString suggestedTranslation;

    double confidence = -1.0;   ///< -1 si el motor no informa confianza.
    /// Texto en vertical (japonés o chino): se lee en columnas, de derecha a
    /// izquierda, y cada columna de arriba abajo.
    bool vertical = false;
    /// Escena a la que pertenece el bloque. Los bloques de la misma escena se
    /// traducen juntos, usando las frases anteriores como contexto. 1 es la
    /// escena por defecto de la página.
    int scene = 1;
    BlockStatus status = BlockStatus::Pending;
    QString engine;
    QVector<FontCandidate> fonts;

    bool textEdited = false;
    bool translationEdited = false;
    bool geometryEdited = false;
    quint64 revision = 0;

    bool hasTranslation() const { return !translation.trimmed().isEmpty(); }
    QJsonObject toJson() const;
    static TextBlock fromJson(const QJsonObject &object);
};

/// Región detectada por un proveedor de OCR; todavía sin identidad de bloque.
struct DetectedRegion {
    QRectF rect;
    QPolygonF polygon;
    QString text;
    /// Otras lecturas de la misma línea, de mejor a peor y sin repetir `text`.
    /// Vacío si el plugin no da opciones o no hay ninguna distinta.
    QStringList alternatives;
    double confidence = -1.0;
    /// La región es una columna de texto vertical.
    bool vertical = false;
};

double intersectionOverUnion(const QRectF &a, const QRectF &b);
QPolygonF rectToPolygon(const QRectF &rect);

/// Marco orientado de un bloque: centro, tamaño en sus propios ejes e
/// inclinación en grados. La inclinación usa la convención de la imagen:
/// positiva gira en sentido horario en pantalla y negativa sube hacia la
/// derecha, igual que el ángulo de una línea detectada.
struct OrientedBox {
    QPointF center;
    double width = 0.0;
    double height = 0.0;
    double angle = 0.0;

    bool isValid() const { return width > 0.0 && height > 0.0; }
};

/// Inclinación del lado superior del polígono, en grados y en [-90, 90].
double polygonAngleDegrees(const QPolygonF &polygon);

/// Cuadrilátero ordenado (sup. izq., sup. der., inf. der., inf. izq.) girado
/// alrededor de su centro.
QPolygonF orientedQuad(const QPointF &center, double width, double height,
                       double angleDegrees);

/// Polígono de un rectángulo girado: conserva el rectángulo cerrado de cinco
/// puntos cuando no está ladeado y devuelve cuatro esquinas cuando lo está.
QPolygonF orientedRectPolygon(const QRectF &rect, double angleDegrees);

/// Obtiene el marco orientado de un bloque a partir de su polígono.
OrientedBox orientedBox(const QRectF &fallbackRect, const QPolygonF &polygon);

} // namespace et
