#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace et {

/// Un sitio de fuentes que la app puede consultar. `id` se guarda en Ajustes
/// (`fonts/providers`), `name` es el nombre visible y `license` es la nota
/// corta que se muestra con la casilla y en los avisos.
struct FontProvider {
    QString id;
    QString name;
    QString license;
};

/// Sitios disponibles, en el orden en que se listan en Ajustes.
QVector<FontProvider> fontProviders();

/// Sitios activos cuando el usuario nunca cambió la selección.
QStringList defaultFontProviders();

/// Sitios activos según Ajustes. Las claves desconocidas se descartan.
QStringList enabledFontProviders();

/// Guarda la selección en `fonts/providers`.
void setEnabledFontProviders(const QStringList &ids);

/// Guarda la cantidad de resultados del comparador en `fonts/resultLimit`.
void setFontResultLimit(int limit);

/// Modo "solo en línea": ignora las fuentes instaladas en el sistema.
bool onlineOnlyFonts();
void setOnlineOnlyFonts(bool onlineOnly);

/// Nombres legibles de una lista de claves, separados por comas.
QString fontProviderNames(const QStringList &ids);

/// Resultados que muestra el comparador de tipografías. De fábrica, los cinco
/// mejores; se puede subir hasta el máximo en Ajustes → Tipografías.
constexpr int kDefaultFontResultLimit = 5;
constexpr int kMaxFontResultLimit = 20;
int fontResultLimit();

/// Familia y clave de descarga de un archivo de fuente. `file` solo se usa en
/// los sitios que piden el nombre exacto del archivo.
struct OnlineFontEntry {
    QString family;
    QString slug;
    QString file;
};

/// Familia y repositorio oficial de GitHub de una fundición.
struct RepoFontEntry {
    QString family;
    QString repo;
};

/// Familias de Google Fonts (SIL Open Font License) de rotulación cómic que la
/// aplicación puede descargar cuando nada de la laptop se parece al recorte.
/// Solo se bajan las que el usuario no tenga ya: la app no redistribuye nada.
QStringList onlineFontFamilies();

/// Familias CJK de Google Fonts (chino, japonés y coreano, SIL OFL 1.1).
/// No entran en la descarga normal: se piden solo cuando el texto que se está
/// comparando usa escritura CJK, porque cada archivo pesa varios MB.
QStringList onlineCjkFontFamilies();

/// Familias de Fontsource, un archivo abierto de fuentes libres servido por
/// jsDelivr. El TTF se pide directo y se guarda para comparar.
QVector<OnlineFontEntry> fontSourceFonts();

/// Familias de Fontshare (Indian Type Foundry): ZIP oficial con OTF y TTF.
/// Es gratis para uso personal y comercial, pero no es OFL: se avisa.
QVector<OnlineFontEntry> fontShareFonts();

/// Open Font Library: ZIP por familia desde su API pública.
QVector<OnlineFontEntry> openFontLibraryFonts();

/// FontPicnic: TTF directo de su archivo abierto (OFL 1.1).
QVector<OnlineFontEntry> fontPicnicFonts();

/// 1001 Fonts: ZIP por fuente desde su enlace de descarga. La licencia es
/// propia de cada fuente.
QVector<OnlineFontEntry> oneThousandOneFonts();

/// FontMeme: ZIP por fuente. La URL necesita el id numérico y el slug.
/// La licencia la define cada fuente (muchas son gratis; revisa la ficha).
struct IdFontEntry {
    QString family;
    int id = 0;
    QString slug;
};
QVector<IdFontEntry> fontMemeFonts();

/// Fontesk: ZIP por id desde su descarga (la URL exige Referer de la ficha).
/// Licencia por fuente.
QVector<IdFontEntry> fonteskFonts();

/// FreeFontZone: ZIP por slug desde su API pública. La licencia varía por fuente.
QVector<OnlineFontEntry> freeFontZoneFonts();

/// FontGet: ZIP por slug. La licencia la define cada fuente.
QVector<OnlineFontEntry> fontGetFonts();

/// font.download: ZIP por slug. La licencia la define cada fuente.
QVector<OnlineFontEntry> fontDownloadFonts();

/// FontSpace: ZIP por código de familia (`/get/family/<code>`). La licencia la
/// define cada fuente; la lista es una selección de rotulación de cómic y manga.
QVector<OnlineFontEntry> fontSpaceFonts();

/// Repositorios oficiales de GitHub de fuentes abiertas. `owner`, `repo` y
/// `branch` arman la URL del ZIP de la rama.
struct OpenRepoFontEntry {
    QString family;
    QString owner;
    QString repo;
    QString branch;
};

/// Fuentes abiertas en GitHub (OpenDyslexic, Atkinson Hyperlegible). Cada
/// ZIP trae su licencia.
QVector<OpenRepoFontEntry> gitHubFonts();

/// Velvetyne: repositorios oficiales de GitHub (OFL 1.1).
QVector<RepoFontEntry> velvetyneFonts();

/// Collletttivo: repositorios oficiales de GitHub (OFL 1.1).
QVector<RepoFontEntry> collletttivoFonts();

/// Respaldo de DaFont: nombre de familia y slug del sitio. DaFont no publica
/// licencias uniformes (cada fuente trae la suya y muchas son solo para uso
/// personal), así que descargamos una lista curada de rotulación de cómic y
/// avisamos de que cada archivo debe revisarse antes de un uso comercial.
struct DaFontEntry {
    QString family;
    QString slug;
};

/// Lista curada de DaFont (sin API oficial; descarga directa por slug).
QVector<DaFontEntry> daFontEntries();

/// Lista curada de Font Squirrel: todo su catálogo está verificado para uso
/// comercial, pero es pequeño (unos cientos de kits). Incluye rotulación
/// y mano para el respaldo en línea.
QStringList fontSquirrelSlugs();

/// Carpeta de caché de esas fuentes, dentro de los datos del usuario.
QString onlineFontsDirectory();

/// Subcarpetas de los sitios indicados que ya tienen fuentes descargadas. Es
/// lo que se registra en el comparador: un sitio desmarcado no aporta nada,
/// aunque sus archivos sigan en el disco.
QStringList onlineFontsDirectories(const QStringList &providers);

/// Primera URL `.ttf` de una hoja `@font-face` de Google Fonts. Devuelve vacío
/// si la hoja no trae ninguna (formato inesperado o respuesta de error).
QString ttfUrlFromCss(const QByteArray &css);

/// Descarga en `directory` las familias que falten de los sitios de
/// `providers` y devuelve cuántos archivos quedan disponibles. `downloaded`
/// cuenta solo los bajados en esta llamada. Una lista vacía no descarga nada.
/// Bloquea mientras descarga: se usa desde el hilo de la interfaz con el aviso
/// de ocupado ya pintado. Cubre Google Fonts, Fontsource, Fontshare, Open Font
/// Library, FontPicnic, Velvetyne, Collletttivo, DaFont, 1001 Fonts, Font
/// Squirrel, GitHub (fuentes abiertas), The League of Moveable Type e
/// indestructible type.
int ensureOnlineFonts(const QString &directory, const QStringList &providers,
                      QString *error, int *downloaded = nullptr, bool includeCjk = false);

} // namespace et
