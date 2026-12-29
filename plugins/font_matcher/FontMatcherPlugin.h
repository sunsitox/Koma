#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QStringList>

#include "core/PluginInterfaces.h"

namespace et {

/// Compara con el catálogo abierto incluido y las fuentes del sistema.
///
/// Devuelve alternativas ordenadas por similitud relativa. No identifica la
/// fuente exacta. Incluye fuentes publicadas en DaFont con su aviso de autor;
/// compara localmente sus glifos, sin usar un buscador web.
class FontMatcherPlugin : public QObject, public IFontMatcher, public IFontLibraryHost
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.editortrad.IFontMatcher/1" FILE "plugin.json")
    Q_INTERFACES(et::IFontMatcher et::IFontLibraryHost)

public:
    QString id() const override { return QStringLiteral("system-fonts"); }
    FontMatcherPlugin();
    QString displayName() const override { return tr("Catálogo de cómic + fuentes instaladas"); }

    FontMatchResponse match(const FontMatchRequest &request) override;
    /// Estilo entre alfabetos: mide grosor, variación del trazo y contraste
    /// vertical/horizontal del recorte y lo compara con una muestra latina de
    /// cada fuente. La búsqueda normal de glifos no cambia.
    FontMatchResponse matchAcrossScripts(const FontMatchRequest &request);

    bool setExtraFontDirectories(const QStringList &directories, QString *error) override;
    QStringList extraFontDirectories() const override { return m_extraDirs; }
    int extraFontFileCount() const override { return m_extraFiles; }
    int extraFamilyCount() const override { return m_extraFamilies; }
    void setCatalogEnabled(bool enabled) override { m_catalogEnabled = enabled; }
    void setOnlineOnly(bool enabled) override { m_onlineOnly = enabled; }

private:
    void clearExtraFonts();
    /// Origen y licencia de una candidata, igual para la búsqueda normal y la
    /// de estilo entre alfabetos.
    void assignProvenance(FontCandidate *candidate, const QString &family) const;

    /// Lo que un estilo da para un texto concreto: proporción y nodos de
    /// contorno. Depende del texto, no del recorte, así que se guarda en disco
    /// y deja de repetirse en cada sugerencia y en cada arranque mientras la
    /// carpeta (nombre, tamaño y fecha de cada archivo) no cambie.
    struct ScanRecord
    {
        /// Proporción propia de la fuente, sin comparar con ningún recorte:
        /// el mismo texto puede llegar con recortes de proporción distinta.
        double aspect = 0.0;
        double nodesPerChar = 0.0;
    };
    void loadScanCache();
    void saveScanCache() const;
    QString scanCachePath() const;
    /// Forma ya normalizada de cada estilo para un texto y un cuerpo, para no
    /// volver a rasterizar lo mismo en la siguiente sugerencia o arranque.
    void loadShapeCache();
    void saveShapeCache() const;

    QHash<QString, QHash<QString, QByteArray>> m_shapesByKey;
    /// Orden de entrada, para no dejar crecer el índice sin límite.
    QStringList m_shapeOrder;
    bool m_shapesLoadTried = false;
    bool m_shapesDirty = false;

    QHash<QString, QHash<QString, ScanRecord>> m_scanByText;
    QByteArray m_scanFolderSignature;
    QByteArray m_scanFamiliesHash;
    bool m_scanLoadTried = false;
    bool m_scanDirty = false;

    QSet<QString> m_catalogFamilies;
    bool m_catalogEnabled = true;
    bool m_onlineOnly = false;
    QVector<int> m_extraFontIds;
    QSet<QString> m_extraFamilyNames; ///< Familias que vinieron de carpetas extra.
    QStringList m_extraDirs;
    int m_extraFiles = 0;
    int m_extraFamilies = 0;
};

} // namespace et
