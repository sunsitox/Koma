#pragma once

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

#include "core/Types.h"

namespace et {

/// Resultado de integrar traducciones propuestas.
struct TranslationApplyResult {
    int applied = 0;    ///< Traducciones nuevas escritas en el bloque.
    int outdated = 0;   ///< Descartadas: el texto cambió después de solicitar.
    int keptEdited = 0; ///< El usuario ya había editado su traducción.
};

/// Agrupa en un bloque las líneas del mismo globo.
///
/// Dos líneas se unen si tienen altura de letra parecida, se solapan en
/// horizontal y el hueco entre ellas es corto. El bloque resultante usa el
/// rectángulo que envuelve las líneas y el texto unido con un espacio. Las
/// columnas verticales no se agrupan: cada una es un bloque.
QVector<DetectedRegion> groupLinesIntoBlocks(const QVector<DetectedRegion> &regions);

/// Documento de trabajo: una imagen y sus bloques de texto.
///
/// El documento es la única fuente de verdad. Las correcciones del usuario se
/// marcan con `textEdited` / `translationEdited` para que volver a ejecutar el
/// OCR o la traducción no las sobrescriba en silencio.
class Document
{
public:
    Document() = default;

    bool loadImage(const QString &path, QString *error);
    void clear();

    bool openProject(const QString &path, QString *error);
    bool saveProject(const QString &path, QString *error);
    QByteArray toJson() const;
    bool fromJson(const QByteArray &json, QString *error);

    const QImage &image() const { return m_image; }
    QSize imageSize() const { return m_imageSize; }
    QString imagePath() const { return m_imagePath; }
    bool hasImage() const { return !m_image.isNull(); }

    QString sourceLanguage() const { return m_sourceLanguage; }
    void setSourceLanguage(const QString &language);
    QString targetLanguage() const { return m_targetLanguage; }
    void setTargetLanguage(const QString &language);

    const QVector<TextBlock> &blocks() const { return m_blocks; }
    int count() const { return m_blocks.size(); }
    TextBlock *blockAt(int index);
    const TextBlock *blockAt(int index) const;
    int indexOfBlockId(const QString &id) const;
    QString newBlockId();

    int addBlock(const QRectF &rect);
    void removeBlock(int index);
    void setBlockRect(int index, const QRectF &rect, bool userEdited = true);
    /// Gira el bloque alrededor de su centro conservando su tamaño girado.
    void setBlockAngle(int index, double angleDegrees, bool userEdited = true);
    /// Fija centro, ancho, alto e inclinación en los ejes del bloque. El
    /// rectángulo del bloque pasa a ser la caja envolvente del cuadrilátero.
    void setBlockFrame(int index, const QPointF &center, double width, double height,
                       double angleDegrees, bool userEdited = true);
    /// Sustituye la geometría por un polígono (cuadrilátero ladeado).
    void setBlockPolygon(int index, const QPolygonF &polygon, bool userEdited = true);
    void setBlockText(int index, const QString &text, bool userEdited = true);
    void setBlockTranslation(int index, const QString &text, bool userEdited = true);
    void setBlockStatus(int index, BlockStatus status);
    void setBlockScene(int index, int scene);
    void setBlockFonts(int index, const QVector<FontCandidate> &candidates);

    /// Mueve un bloque a otra posición del orden de lectura.
    bool moveBlock(int from, int to);

    /// Integra una nueva detección. Devuelve cuántos bloques se añadieron.
    /// Conserva el texto y la traducción editados por el usuario.
    int applyDetectedRegions(const QVector<DetectedRegion> &regions, const QString &engine);

    /// Aplica traducciones propuestas sin sobrescribir las editadas.
    /// `requestedTexts` guarda el texto que tenía cada bloque al pedir la
    /// traducción: una respuesta cuya entrada ya cambió se descarta.
    TranslationApplyResult applyTranslations(const QHash<QString, QString> &translations,
                                              const QHash<QString, QString> &requestedTexts = {},
                                              bool force = false);

    /// Texto que se traduce: la transcripción vigente de cada bloque útil.
    QVector<QPair<QString, QString>> translationItems() const;
    QString contextSummary() const;

    /// Escenas presentes, en el orden en que aparecen sus primeros bloques.
    QVector<int> sceneNumbers() const;
    /// Número de escena más alto (al menos 1).
    int maxScene() const;
    /// Bloques útiles de una escena, en orden de lectura.
    QVector<QPair<QString, QString>> translationItemsForScene(int scene) const;
    /// Textos de los bloques anteriores de la misma escena, para usarlos como
    /// contexto al traducir uno concreto.
    QStringList sceneContextBefore(int scene, const QString &blockId) const;

    /// Reordena por orden de lectura aproximado (filas y luego columnas).
    void sortBlocksInReadingOrder();

    bool isDirty() const { return m_dirty; }
    void markClean() { m_dirty = false; }

    QString projectPath() const { return m_projectPath; }

    QString imageFileName() const;

private:
    void recomputeFingerprint();

    QImage m_image;
    QSize m_imageSize;
    QString m_imagePath;
    QString m_fingerprint;
    QString m_projectPath;
    QString m_sourceLanguage = QStringLiteral("auto");
    QString m_targetLanguage = QStringLiteral("es");
    QVector<TextBlock> m_blocks;
    quint64 m_idCounter = 0;
    bool m_dirty = false;
};

} // namespace et
