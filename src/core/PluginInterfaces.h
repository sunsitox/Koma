#pragma once

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>
#include <QtPlugin>

#include "core/Types.h"

namespace et {

struct Document;

/// Etapa de un trabajo y su avance. `total` 0 significa «sin total conocido».
struct TaskProgress {
    QString stage;
    int step = 0;
    int total = 0;
};

/// Control cooperativo que comparte la interfaz con los plugins.
///
/// Es opcional: un plugin puede ignorar `control` y seguir funcionando igual.
/// La cancelación se atiende entre etapas, en los puntos donde el plugin puede
/// detenerse sin dejar resultados a medias.
class TaskControl
{
public:
    virtual ~TaskControl() = default;

    virtual bool isCancelled() const = 0;

    /// Publica la etapa actual. Devuelve false si ya se canceló y el plugin debe
    /// detenerse antes de empezar la etapa siguiente.
    virtual bool reportProgress(const QString &stage, int step, int total) = 0;
};

// ------------------------------------------------------------------ OCR

struct OcrRequest {
    QImage image;
    QString language; ///< Código elegido; "auto" si el usuario no lo fija.
    /// Lecturas por línea que se piden: 1 (solo la mejor, por defecto), 2 o 3.
    /// Las lecturas de más van en `DetectedRegion::alternatives`; cada una
    /// añade una pasada de reconocimiento por línea.
    int alternatives = 1;
    TaskControl *control = nullptr; ///< Opcional: cancelación y progreso.
};

/// Desglose de tiempos de una detección, en milisegundos. Permite medir carga
/// de modelos, inferencia y post-proceso por separado, y saber si la respuesta
/// vino de la caché.
struct OcrMetrics {
    qint64 loadMs = 0;
    qint64 detectMs = 0;
    qint64 preprocessMs = 0;
    qint64 inferenceMs = 0;
    qint64 postprocessMs = 0;
    qint64 totalMs = 0;
    bool cacheHit = false;
};

struct OcrResponse {
    bool ok = false;
    /// La cancelación es un resultado propio, no un error: no hay regiones.
    bool cancelled = false;
    QString error;
    QString engine;
    QStringList warnings;
    QVector<DetectedRegion> regions;
    OcrMetrics metrics;
};

/// Detecta y transcribe texto. Se invoca desde un hilo de trabajo: la
/// implementación no debe tocar la interfaz.
class IOcrProvider
{
public:
    virtual ~IOcrProvider() = default;
    virtual QString id() const = 0;
    virtual QString displayName() const = 0;
    virtual QStringList languages() const = 0;
    virtual OcrResponse detect(const OcrRequest &request) = 0;
};

// ----------------------------------------------------------- traducción

struct TranslationRequest {
    QString sourceLanguage;
    QString targetLanguage;
    QVector<QPair<QString, QString>> items; ///< identificador de bloque, texto
    QString context;                        ///< frases anteriores de la misma escena, separadas por saltos de línea
    QVariantMap config;                     ///< endpoint, clave, etc.
    TaskControl *control = nullptr;         ///< Opcional: cancelación y progreso.
};

struct TranslationResponse {
    bool ok = false;
    /// Cancelado antes de aplicar: no se devuelven traducciones parciales.
    bool cancelled = false;
    QString error;
    QHash<QString, QString> translations;
};

class ITranslationProvider
{
public:
    virtual ~ITranslationProvider() = default;
    virtual QString id() const = 0;
    virtual QString displayName() const = 0;
    virtual QStringList languages() const = 0;
    virtual QVariantMap defaultConfig() const { return {}; }
    virtual TranslationResponse translate(const TranslationRequest &request) = 0;
};

// ------------------------------------------------------------ tipografía

struct FontMatchRequest {
    QImage crop;
    QString text;
    /// El recorte es una columna vertical (japonés o chino): las letras van
    /// apiladas de arriba abajo y el comparador las girará con la candidata.
    bool vertical = false;
    /// Búsqueda de estilo en otro abecedario: no compara la forma de las
    /// letras (un ideograma no se parece a una «A»), sino medidas de estilo
    /// del recorte contra fuentes del alfabeto de `targetLanguage`. Solo se
    /// ejecuta cuando la interfaz lo pide; con false no cambia nada.
    bool crossScript = false;
    /// Código del idioma de destino ("es", "en", "fr"...). Define el
    /// alfabeto de las candidatas. Vacío: español.
    QString targetLanguage;
    /// Texto de destino (la traducción del bloque) para comprobar que la
    /// fuente tiene sus glifos y para la vista previa. Vacío: muestra del
    /// idioma de destino.
    QString targetText;
    TaskControl *control = nullptr;
};

struct FontMatchResponse {
    bool ok = false;
    bool cancelled = false;
    QString error;
    QVector<FontCandidate> candidates;
};

class IFontMatcher
{
public:
    virtual ~IFontMatcher() = default;
    virtual QString id() const = 0;
    virtual QString displayName() const = 0;
    virtual FontMatchResponse match(const FontMatchRequest &request) = 0;
};

/// Capacidad opcional del comparador: leer tipografías de carpetas propias
/// del usuario sin instalarlas. Vacío significa «desactivado».
///
/// La app nunca copia ni empaqueta esos archivos: solo los registra en el
/// proceso mientras dura la sesión y solo si el usuario indica la carpeta.
class IFontLibraryHost
{
public:
    virtual ~IFontLibraryHost() = default;

    /// Aplica la lista de carpetas (vacía desactiva). Devuelve false si alguna
    /// no existe o no contiene tipografías; `error` explica cuál.
    virtual bool setExtraFontDirectories(const QStringList &directories, QString *error) = 0;
    virtual QStringList extraFontDirectories() const = 0;
    /// Carpetas leídas y familias registradas de verdad en este proceso.
    virtual int extraFontFileCount() const = 0;
    virtual int extraFamilyCount() const = 0;

    /// Activa o desactiva el catálogo incluido (fuentes empaquetadas).
    /// Por defecto está activo.
    virtual void setCatalogEnabled(bool) {}

    /// Modo solo en línea: ignora las fuentes instaladas en el sistema.
    virtual void setOnlineOnly(bool) {}
};

// ----------------------------------------------------------- exportación

struct ExportOptions {
    bool onlyTranslations = false;
};

struct ExportRequest {
    const Document *document = nullptr;
    ExportOptions options;
    TaskControl *control = nullptr;
};

struct ExportResponse {
    bool ok = false;
    /// Cancelado: `data` queda vacío y no se escribe ningún archivo.
    bool cancelled = false;
    QString error;
    QByteArray data;
    QString suggestedFileName;
};

class ITextExporter
{
public:
    virtual ~ITextExporter() = default;
    virtual QString id() const = 0;
    virtual QString displayName() const = 0;
    virtual QString fileExtension() const = 0;
    virtual ExportResponse build(const ExportRequest &request) = 0;
};

} // namespace et

Q_DECLARE_INTERFACE(et::IOcrProvider, "org.editortrad.IOcrProvider/1")
Q_DECLARE_INTERFACE(et::ITranslationProvider, "org.editortrad.ITranslationProvider/1")
Q_DECLARE_INTERFACE(et::IFontMatcher, "org.editortrad.IFontMatcher/1")
Q_DECLARE_INTERFACE(et::IFontLibraryHost, "org.editortrad.IFontLibraryHost/1")
Q_DECLARE_INTERFACE(et::ITextExporter, "org.editortrad.ITextExporter/1")
