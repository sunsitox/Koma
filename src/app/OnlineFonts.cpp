#include "OnlineFonts.h"

#include <private/qzipreader_p.h>

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QThread>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <atomic>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace et {
namespace {

constexpr int kMinimumFontBytes = 4096;
constexpr int kTimeoutMs = 30000;

/// Versión de la lista de sitios. Sube cuando se añade un sitio nuevo o
/// cambia la selección de fábrica.
constexpr int kProvidersVersion = 6;

/// Sitios que llegaron después de la primera versión: al actualizar entran
/// activos, porque el usuario nunca los pudo elegir.
QStringList providersAddedInVersion2()
{
    return {QStringLiteral("openfontlibrary"), QStringLiteral("fontpicnic"),
            QStringLiteral("velvetyne"), QStringLiteral("collletttivo")};
}

/// Sitios añadidos en la versión 3.
QStringList providersAddedInVersion3()
{
    return {QStringLiteral("1001fonts"), QStringLiteral("github")};
}

/// Sitios añadidos en la versión 6.
QStringList providersAddedInVersion6()
{
    return {QStringLiteral("fontspace")};
}

/// Petición bloqueante sobre un gestor de red concreto. Cada hilo crea el suyo:
/// un QNetworkAccessManager no se puede compartir entre hilos.
QByteArray fetchWith(QNetworkAccessManager &manager, const QUrl &url, QString *error,
                     const QUrl &referer = QUrl())
{
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36"));
    if (referer.isValid())
        request.setRawHeader("Referer", referer.toEncoded());
    QNetworkReply *reply = manager.get(request);

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(kTimeoutMs);
    loop.exec();

    QByteArray data;
    if (!reply->isFinished()) {
        reply->abort();
        if (error)
            *error = QCoreApplication::translate("OnlineFonts", "La descarga tardó demasiado.");
    } else if (reply->error() != QNetworkReply::NoError) {
        if (error)
            *error = reply->errorString();
    } else {
        data = reply->readAll();
    }
    reply->deleteLater();
    return data;
}

/// Descarga suelta, solo para lo que no se puede agrupar.
QByteArray fetch(const QUrl &url, QString *error)
{
    QNetworkAccessManager manager;
    return fetchWith(manager, url, error);
}

/// RAM libre del equipo, en MB. Sirve para no abrir más descargas de las que el
/// equipo puede sostener sin ahogarse.
int freeMemoryMb()
{
#ifdef Q_OS_WIN
    MEMORYSTATUSEX status;
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status))
        return int(status.ullAvailPhys / (1024 * 1024));
#endif
    return 2048;
}

/// Descargas a la vez. Cada una guarda su ZIP en memoria mientras lo abre, así
/// que con 4 GB o menos se queda en una sola descarga.
int parallelDownloads()
{
    const int jobs = freeMemoryMb() / 96;
    if (jobs < 1)
        return 1;
    if (jobs > 8)
        return 8;
    return jobs;
}

bool looksLikeFont(const QByteArray &data)
{
    return data.size() >= kMinimumFontBytes
           && (data.startsWith(QByteArray::fromHex("00010000")) || data.startsWith("OTTO")
               || data.startsWith("ttcf"));
}

struct FetchItem {
    QByteArray data;
    QString error;
};

/// Descarga varias URLs a la vez y devuelve los cuerpos en el mismo orden. Cada
/// hilo abre su propio gestor de red; el reparto es una cola con índice.
QVector<FetchItem> fetchBatch(const QVector<QUrl> &urls, int concurrency,
                              const QVector<QUrl> &referers = QVector<QUrl>())
{
    QVector<FetchItem> results(urls.size());
    if (urls.isEmpty())
        return results;
    if (concurrency < 1)
        concurrency = 1;
    if (concurrency > urls.size())
        concurrency = urls.size();

    std::atomic<int> next{0};
    QVector<QThread *> threads;
    for (int i = 0; i < concurrency; ++i) {
        threads << QThread::create([&urls, &results, &next, &referers] {
            QNetworkAccessManager manager;
            for (;;) {
                const int index = next.fetch_add(1);
                if (index >= urls.size())
                    break;
                const QUrl ref = (referers.size() > index) ? referers.at(index) : QUrl();
                results[index].data = fetchWith(manager, urls.at(index), &results[index].error, ref);
            }
        });
    }
    for (QThread *thread : threads)
        thread->start();
    for (QThread *thread : threads) {
        thread->wait();
        delete thread;
    }
    return results;
}

bool saveFile(const QString &path, const QByteArray &data);

/// Lee un ZIP en memoria (sin procesos ni carpetas temporales) y guarda sus
/// .ttf/.otf/.ttc en `destDir`. Con `ttfOnly` se ignoran los OTF: algunos ZIP
/// traen el mismo estilo en los dos formatos. Devuelve cuántos archivos dejó.
/// La licencia que viaja dentro se guarda como `<licensePrefix>-LICENSE.txt`.
int extractZipFonts(const QByteArray &zipData, const QString &destDir, QString *error,
                    bool ttfOnly = false, const QString &licensePrefix = QString())
{
    QByteArray bufferData = zipData;
    QBuffer buffer(&bufferData);
    if (!buffer.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QCoreApplication::translate("OnlineFonts", "No se pudo descomprimir el ZIP.");
        return 0;
    }
    QZipReader zip(&buffer);
    if (!zip.isReadable()) {
        if (error)
            *error = QCoreApplication::translate("OnlineFonts", "No se pudo descomprimir el ZIP.");
        return 0;
    }

    int copied = 0;
    QString licenseEntry;
    const QVector<QZipReader::FileInfo> entries = zip.fileInfoList();
    for (const QZipReader::FileInfo &info : entries) {
        if (!info.isFile)
            continue;
        const QString name = info.filePath;
        const QString base = QFileInfo(name).fileName();
        if (base.isEmpty() || base.startsWith(QStringLiteral("._")))
            continue;
        const QString suffix = QFileInfo(name).suffix().toLower();
        if (suffix == QStringLiteral("ttf") || suffix == QStringLiteral("otf")
            || suffix == QStringLiteral("ttc")) {
            if (ttfOnly && suffix != QStringLiteral("ttf"))
                continue;
            if (info.size < kMinimumFontBytes)
                continue;
            const QByteArray font = zip.fileData(name);
            if (font.size() < kMinimumFontBytes)
                continue;
            if (saveFile(QDir(destDir).filePath(base), font))
                ++copied;
        } else if (!licensePrefix.isEmpty() && licenseEntry.isEmpty() && info.size >= 64
                   && (base.contains(QStringLiteral("licen"), Qt::CaseInsensitive)
                       || base.contains(QStringLiteral("ofl"), Qt::CaseInsensitive)
                       || base.contains(QStringLiteral("copyright"), Qt::CaseInsensitive))) {
            licenseEntry = name;
        }
    }
    if (!licenseEntry.isEmpty()) {
        const QString target = QDir(destDir).filePath(licensePrefix + QStringLiteral("-LICENSE.txt"));
        if (!QFile::exists(target))
            saveFile(target, zip.fileData(licenseEntry));
    }
    zip.close();
    return copied;
}

bool fontFileExists(const QDir &dir, const QString &family)
{
    return QFile::exists(dir.filePath(family + QStringLiteral(".ttf")));
}

/// Marcador que deja un ZIP ya extraído: los .ttf dentro del ZIP no se llaman
/// como la familia, así que sin marcador se volvería a descargar cada vez.
/// El marcador guarda cuántos archivos dejó, para contarlos sin volver a bajar.
void markZipDone(const QDir &dir, const QString &slug, int count)
{
    QFile marker(dir.filePath(QStringLiteral(".done-") + slug));
    if (!marker.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return;
    marker.write(QByteArray::number(count));
    marker.close();
}

/// Archivos que dejó un ZIP ya extraído, o -1 si no hay marcador.
int zipDoneCount(const QDir &dir, const QString &slug)
{
    QFile marker(dir.filePath(QStringLiteral(".done-") + slug));
    if (!marker.exists())
        return -1;
    if (!marker.open(QIODevice::ReadOnly))
        return 0;
    bool ok = false;
    const int count = QString::fromUtf8(marker.readAll()).trimmed().toInt(&ok);
    return ok ? count : 0;
}

/// Escritura atómica: el archivo aparece completo o no aparece.
bool saveFile(const QString &path, const QByteArray &data)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

} // namespace

QStringList onlineFontFamilies()
{
    // Rotulación de cómic, manga y cartel, con licencia OFL. Ninguna está en el
    // catálogo que viaja con la app: son el respaldo cuando nada local encaja.
    return {
        QStringLiteral("Permanent Marker"),
        QStringLiteral("Luckiest Guy"),
        QStringLiteral("Bungee"),
        QStringLiteral("Titan One"),
        QStringLiteral("Sigmar One"),
        QStringLiteral("Chewy"),
        QStringLiteral("Slackey"),
        QStringLiteral("Creepster"),
        QStringLiteral("Gloria Hallelujah"),
        QStringLiteral("Rock Salt"),
        QStringLiteral("Amatic SC"),
        QStringLiteral("Caveat Brush"),
        QStringLiteral("Sedgwick Ave"),
        QStringLiteral("Sriracha"),
        QStringLiteral("Schoolbell"),
        QStringLiteral("Reenie Beanie"),
        QStringLiteral("Mansalva"),
        QStringLiteral("Balsamiq Sans"),
        QStringLiteral("Rowdies"),
        QStringLiteral("Lilita One"),
        QStringLiteral("Boogaloo"),
        QStringLiteral("Knewave"),
        QStringLiteral("Fugaz One"),
        QStringLiteral("Carter One"),
        // Segunda tanda: rotulación redondeada y manuscrita para manga y
        // cómic. Las tres primeras tailandesas incluyen latín dibujado a mano.
        QStringLiteral("Bubblegum Sans"),
        QStringLiteral("Baloo 2"),
        QStringLiteral("Fredoka"),
        QStringLiteral("Mali"),
        QStringLiteral("Itim"),
        QStringLiteral("Pridi"),
        QStringLiteral("K2D"),
        QStringLiteral("Bai Jamjuree"),
        QStringLiteral("Chakra Petch"),
        QStringLiteral("Sniglet"),
        QStringLiteral("Griffy"),
        QStringLiteral("Loved by the King"),
        QStringLiteral("Just Another Hand"),
        QStringLiteral("Nothing You Could Do"),
        QStringLiteral("Homemade Apple"),
        // Tercera tanda: rotulación de cómic y rótulos con contorno. Letras
        // gruesas, redondeadas o inclinadas parecidas a las de "I'M FLYING!?",
        // "EVER!" y "HELP!" (SIL OFL 1.1).
        QStringLiteral("Londrina Solid"),
        QStringLiteral("Londrina Shadow"),
        QStringLiteral("Londrina Outline"),
        QStringLiteral("Chango"),
        QStringLiteral("Spicy Rice"),
        QStringLiteral("Risque"),
        QStringLiteral("Ribeye"),
        QStringLiteral("Lalezar"),
        QStringLiteral("Kavoon"),
        QStringLiteral("Modak"),
        QStringLiteral("Rammetto One"),
        QStringLiteral("Rubik Bubbles"),
        QStringLiteral("Rubik Wet Paint"),
        QStringLiteral("Bagel Fat One"),
        QStringLiteral("Grandstander"),
        QStringLiteral("Bakbak One"),
        QStringLiteral("Shrikhand"),
        QStringLiteral("Coiny"),
        QStringLiteral("Bowlby One"),
        QStringLiteral("Ewert"),
        QStringLiteral("Racing Sans One"),
        QStringLiteral("Kaushan Script"),
        QStringLiteral("Oleo Script"),
        QStringLiteral("Pacifico"),
        // Cuarta tanda: rotulación de cómic y manuscrita de bocadillo muy usada.
        QStringLiteral("Bangers"),
        QStringLiteral("Comic Neue"),
        QStringLiteral("Chicle"),
        QStringLiteral("Passion One"),
        QStringLiteral("Gochi Hand"),
        QStringLiteral("Indie Flower"),
        QStringLiteral("Architects Daughter"),
        QStringLiteral("Covered By Your Grace"),
        QStringLiteral("Just Me Again Down Here"),
        QStringLiteral("Patrick Hand"),
        QStringLiteral("Shadows Into Light"),
        QStringLiteral("Shadows Into Light Two"),
        QStringLiteral("Kalam"),
        QStringLiteral("Handlee"),
        QStringLiteral("Caveat"),
        QStringLiteral("Neucha"),
        QStringLiteral("Pangolin"),
        QStringLiteral("Bad Script"),
        QStringLiteral("Marck Script"),
        QStringLiteral("Underdog"),
        QStringLiteral("Pompiere"),
        QStringLiteral("Short Stack"),
        QStringLiteral("Coming Soon"),
        QStringLiteral("Crafty Girls"),
        QStringLiteral("Walter Turncoat"),
        QStringLiteral("Patrick Hand SC"),
        QStringLiteral("Faster One"),
        QStringLiteral("Sonsie One"),
        QStringLiteral("Delius"),
        QStringLiteral("Bowlby One SC"),
    };
}

QStringList onlineCjkFontFamilies()
{
    // Rotulación y mano para manga, manhua y manhwa, con licencia OFL 1.1.
    // Una sans y una display por idioma, más dos manuscritas por idioma, para
    // que el respaldo en línea tenga algo que ofrecer cuando el sistema solo
    // trae las fuentes CJK de oficina (YaHei, SimSun, Yu Gothic, Malgun...).
    return {
        QStringLiteral("Noto Sans JP"),
        QStringLiteral("Yusei Magic"),
        QStringLiteral("Hachi Maru Pop"),
        QStringLiteral("Dela Gothic One"),
        QStringLiteral("Noto Sans KR"),
        QStringLiteral("Nanum Pen Script"),
        QStringLiteral("Jua"),
        QStringLiteral("Do Hyeon"),
        QStringLiteral("Noto Sans SC"),
        QStringLiteral("ZCOOL KuaiLe"),
        QStringLiteral("Ma Shan Zheng"),
        QStringLiteral("Long Cang"),
    };
}

QVector<FontProvider> fontProviders()
{
    // Las notas son claves de traducción: en Ajustes y en los avisos deben
    // seguir el idioma de la interfaz, no quedarse siempre en español.
    const auto tr = [](const char *text) {
        return QCoreApplication::translate("OnlineFonts", text);
    };
    const QString ofl = tr("SIL OFL. Uso comercial permitido.");
    return {
        {QStringLiteral("google"), QStringLiteral("Google Fonts"), ofl},
        {QStringLiteral("fontsource"), QStringLiteral("Fontsource"),
         tr("Archivo abierto de fuentes libres (OFL/Apache). TTF directo.")},
        {QStringLiteral("fontshare"), QStringLiteral("Fontshare"),
         tr("De Indian Type Foundry. Gratis para uso personal y comercial; no es OFL.")},
        {QStringLiteral("openfontlibrary"), QStringLiteral("Open Font Library"),
         tr("Licencia libre (OFL u otra abierta). Revisa la licencia del ZIP.")},
        {QStringLiteral("fontpicnic"), QStringLiteral("FontPicnic"),
         tr("Archivo abierto, SIL OFL 1.1. Uso comercial permitido.")},
        {QStringLiteral("velvetyne"), QStringLiteral("Velvetyne"),
         tr("SIL OFL 1.1. Uso comercial permitido.")},
        {QStringLiteral("collletttivo"), QStringLiteral("Collletttivo"),
         tr("SIL OFL 1.1. Uso comercial permitido.")},
        {QStringLiteral("fontsquirrel"), QStringLiteral("Font Squirrel"),
         tr("Catálogo verificado para uso comercial.")},
        {QStringLiteral("league"), QStringLiteral("The League of Moveable Type"), ofl},
        {QStringLiteral("indestructible"), QStringLiteral("indestructible type"), ofl},
        {QStringLiteral("dafont"), QStringLiteral("DaFont"),
         tr("Licencia por fuente. Muchas solo para uso personal.")},
        {QStringLiteral("1001fonts"), QStringLiteral("1001 Fonts"),
         tr("Licencia por fuente. Revisa la ficha antes de usarla.")},
        {QStringLiteral("github"), tr("GitHub (fuentes abiertas)"),
         tr("Licencias abiertas (OFL u otras). Revisa el archivo de licencia.")},
        {QStringLiteral("fontmeme"), QStringLiteral("FontMeme"),
         tr("Licencia por fuente. Revisa la ficha antes de usarla.")},
        {QStringLiteral("fontesk"), QStringLiteral("Fontesk"),
         tr("Licencia por fuente. Revisa la ficha antes de usarla.")},
        {QStringLiteral("freefontzone"), QStringLiteral("FreeFontZone"),
         tr("Licencia por fuente. Revisa la ficha antes de usarla.")},
        {QStringLiteral("fontget"), QStringLiteral("FontGet"),
         tr("Licencia por fuente. Revisa la ficha antes de usarla.")},
        {QStringLiteral("fontdownload"), QStringLiteral("font.download"),
         tr("Licencia por fuente. Revisa la ficha antes de usarla.")},
        {QStringLiteral("fontspace"), QStringLiteral("FontSpace"),
         tr("Licencia por fuente. Revisa la ficha antes de usarla.")},
    };
}

QStringList defaultFontProviders()
{
    // Solo unos pocos sitios estables de fábrica: la primera búsqueda en línea
    // tarda menos y falla menos. Los demás se activan en Ajustes → Tipografías.
    return {QStringLiteral("google"), QStringLiteral("fontsource"),
            QStringLiteral("fontsquirrel"), QStringLiteral("fontmeme"),
            QStringLiteral("fontesk"), QStringLiteral("freefontzone"),
            QStringLiteral("fontget"), QStringLiteral("fontdownload"),
            QStringLiteral("fontspace")};
}

QStringList enabledFontProviders()
{
    QSettings settings;
    if (!settings.contains(QStringLiteral("fonts/providers")))
        return defaultFontProviders();
    QStringList saved = settings.value(QStringLiteral("fonts/providers")).toStringList();
    const int version = settings.value(QStringLiteral("fonts/providersVersion"), 1).toInt();
    if (version < kProvidersVersion) {
        const auto add = [&saved](const QStringList &ids) {
            for (const QString &id : ids) {
                if (!saved.contains(id))
                    saved << id;
            }
        };
        if (version < 2)
            add(providersAddedInVersion2());
        if (version < 3)
            add(providersAddedInVersion3());
        if (version >= 4 && version < 6)
            add(providersAddedInVersion6());
        saved.removeAll(QStringLiteral("leslez"));
        // Hasta la versión 3 todos los sitios venían marcados de fábrica. Si
        // el usuario nunca desmarcó ninguno, se pasa a la selección ligera;
        // si ya había elegido su propia lista, se respeta.
        int present = 0;
        for (const FontProvider &provider : fontProviders()) {
            if (saved.contains(provider.id))
                ++present;
        }
        if (version < 4 && present == fontProviders().size())
            saved = defaultFontProviders();
        settings.setValue(QStringLiteral("fonts/providers"), saved);
        settings.setValue(QStringLiteral("fonts/providersVersion"), kProvidersVersion);
    }
    QStringList known;
    for (const FontProvider &provider : fontProviders()) {
        if (saved.contains(provider.id))
            known << provider.id;
    }
    return known;
}

void setEnabledFontProviders(const QStringList &ids)
{
    QStringList known;
    for (const FontProvider &provider : fontProviders()) {
        if (ids.contains(provider.id))
            known << provider.id;
    }
    QSettings settings;
    settings.setValue(QStringLiteral("fonts/providers"), known);
    settings.setValue(QStringLiteral("fonts/providersVersion"), kProvidersVersion);
}

int fontResultLimit()
{
    QSettings settings;
    const int saved = settings.value(QStringLiteral("fonts/resultLimit"),
                                     kDefaultFontResultLimit).toInt();
    return std::clamp(saved, kDefaultFontResultLimit, kMaxFontResultLimit);
}

void setFontResultLimit(int limit)
{
    QSettings settings;
    settings.setValue(QStringLiteral("fonts/resultLimit"),
                      std::clamp(limit, kDefaultFontResultLimit, kMaxFontResultLimit));
}

bool onlineOnlyFonts()
{
    return QSettings().value(QStringLiteral("fonts/onlineOnly"), false).toBool();
}

void setOnlineOnlyFonts(bool onlineOnly)
{
    QSettings settings;
    settings.setValue(QStringLiteral("fonts/onlineOnly"), onlineOnly);
}

QString fontProviderNames(const QStringList &ids)
{
    QStringList names;
    for (const FontProvider &provider : fontProviders()) {
        if (ids.contains(provider.id))
            names << provider.name;
    }
    return names.isEmpty() ? QStringLiteral("—") : names.join(QStringLiteral(", "));
}

QVector<OnlineFontEntry> fontSourceFonts()
{
    // Rotulación y cartel que no están en la lista de Google ni en el catálogo.
    return {
        {QStringLiteral("Alfa Slab One"), QStringLiteral("alfa-slab-one")},
        {QStringLiteral("Paytone One"), QStringLiteral("paytone-one")},
        {QStringLiteral("Righteous"), QStringLiteral("righteous")},
        {QStringLiteral("Bowlby One SC"), QStringLiteral("bowlby-one-sc")},
        {QStringLiteral("Ultra"), QStringLiteral("ultra")},
        {QStringLiteral("Russo One"), QStringLiteral("russo-one")},
        {QStringLiteral("Yellowtail"), QStringLiteral("yellowtail")},
        {QStringLiteral("Patrick Hand"), QStringLiteral("patrick-hand")},
        {QStringLiteral("Monoton"), QStringLiteral("monoton")},
        {QStringLiteral("Bungee Shade"), QStringLiteral("bungee-shade")},
        {QStringLiteral("Archivo Black"), QStringLiteral("archivo-black")},
        {QStringLiteral("Bangers"), QStringLiteral("bangers")},
        {QStringLiteral("Comic Neue"), QStringLiteral("comic-neue")},
        {QStringLiteral("Gochi Hand"), QStringLiteral("gochi-hand")},
        {QStringLiteral("Indie Flower"), QStringLiteral("indie-flower")},
        {QStringLiteral("Architects Daughter"), QStringLiteral("architects-daughter")},
        {QStringLiteral("Covered By Your Grace"), QStringLiteral("covered-by-your-grace")},
        {QStringLiteral("Just Me Again Down Here"), QStringLiteral("just-me-again-down-here")},
        {QStringLiteral("Shadows Into Light"), QStringLiteral("shadows-into-light")},
        {QStringLiteral("Kalam"), QStringLiteral("kalam")},
        {QStringLiteral("Handlee"), QStringLiteral("handlee")},
        {QStringLiteral("Caveat"), QStringLiteral("caveat")},
        {QStringLiteral("Neucha"), QStringLiteral("neucha")},
        {QStringLiteral("Pangolin"), QStringLiteral("pangolin")},
        {QStringLiteral("Bad Script"), QStringLiteral("bad-script")},
        {QStringLiteral("Marck Script"), QStringLiteral("marck-script")},
        {QStringLiteral("Underdog"), QStringLiteral("underdog")},
        {QStringLiteral("Pompiere"), QStringLiteral("pompiere")},
        {QStringLiteral("Short Stack"), QStringLiteral("short-stack")},
        {QStringLiteral("Coming Soon"), QStringLiteral("coming-soon")},
        {QStringLiteral("Crafty Girls"), QStringLiteral("crafty-girls")},
        {QStringLiteral("Passion One"), QStringLiteral("passion-one")},
        {QStringLiteral("Permanent Marker"), QStringLiteral("permanent-marker")},
        {QStringLiteral("Luckiest Guy"), QStringLiteral("luckiest-guy")},
        {QStringLiteral("Chewy"), QStringLiteral("chewy")},
        {QStringLiteral("Bungee"), QStringLiteral("bungee")},
        {QStringLiteral("Titan One"), QStringLiteral("titan-one")},
        {QStringLiteral("Sigmar One"), QStringLiteral("sigmar-one")},
        {QStringLiteral("Carter One"), QStringLiteral("carter-one")},
        {QStringLiteral("Boogaloo"), QStringLiteral("boogaloo")},
        {QStringLiteral("Sniglet"), QStringLiteral("sniglet")},
        {QStringLiteral("Itim"), QStringLiteral("itim")},
        {QStringLiteral("Mali"), QStringLiteral("mali")},
        {QStringLiteral("Sriracha"), QStringLiteral("sriracha")},
        {QStringLiteral("Pacifico"), QStringLiteral("pacifico")},
        {QStringLiteral("Fredoka"), QStringLiteral("fredoka")},
        {QStringLiteral("Bubblegum Sans"), QStringLiteral("bubblegum-sans")},
        {QStringLiteral("Londrina Solid"), QStringLiteral("londrina-solid")},
    };
}

QVector<OnlineFontEntry> fontShareFonts()
{
    return {
        {QStringLiteral("Comico"), QStringLiteral("comico")},
        {QStringLiteral("Boxing"), QStringLiteral("boxing")},
        {QStringLiteral("Tanker"), QStringLiteral("tanker")},
        {QStringLiteral("Striper"), QStringLiteral("striper")},
        {QStringLiteral("Chubbo"), QStringLiteral("chubbo")},
        {QStringLiteral("Technor"), QStringLiteral("technor")},
    };
}

QVector<OnlineFontEntry> openFontLibraryFonts()
{
    // Rotulación y mano con licencia abierta del catálogo de Font Library.
    return {
        {QStringLiteral("Obuu"), QStringLiteral("obuu"), QString()},
        {QStringLiteral("Sixrow"), QStringLiteral("sixrow"), QString()},
        {QStringLiteral("The Alarm"), QStringLiteral("the-alarm"), QString()},
        {QStringLiteral("Destroya"), QStringLiteral("destroya"), QString()},
        {QStringLiteral("Silverblade"), QStringLiteral("silverblade"), QString()},
        {QStringLiteral("Patchwork"), QStringLiteral("patchwork"), QString()},
        {QStringLiteral("Sputnik"), QStringLiteral("sputnik"), QString()},
        {QStringLiteral("Monumental"), QStringLiteral("monumental"), QString()},
        {QStringLiteral("Funtype"), QStringLiteral("funtype"), QString()},
        {QStringLiteral("Clayborn"), QStringLiteral("clayborn"), QString()},
    };
}

QVector<OnlineFontEntry> fontPicnicFonts()
{
    // El archivo pide el nombre exacto del TTF dentro de la carpeta de la familia.
    return {
        {QStringLiteral("Coiny"), QStringLiteral("coiny"), QStringLiteral("Coiny-Regular.ttf")},
        {QStringLiteral("Shrikhand"), QStringLiteral("shrikhand"),
         QStringLiteral("Shrikhand-Regular.ttf")},
        {QStringLiteral("Abril Fatface"), QStringLiteral("abrilfatface"),
         QStringLiteral("AbrilFatface-Regular.ttf")},
        {QStringLiteral("Kalam"), QStringLiteral("kalam"), QStringLiteral("Kalam-Regular.ttf")},
        {QStringLiteral("Shadows Into Light"), QStringLiteral("shadowsintolight"),
         QStringLiteral("ShadowsIntoLight.ttf")},
    };
}

QVector<OnlineFontEntry> oneThousandOneFonts()
{
    // Rotulación de cómic y cartel. El slug es el del enlace de descarga.
    return {
        {QStringLiteral("Komika Text"), QStringLiteral("komika-text")},
        {QStringLiteral("Anime Ace"), QStringLiteral("anime-ace")},
        {QStringLiteral("Capture It"), QStringLiteral("capture-it")},
        {QStringLiteral("Edo"), QStringLiteral("edo")},
        {QStringLiteral("Qilka"), QStringLiteral("qilka")},
        {QStringLiteral("Child Hood"), QStringLiteral("child-hood")},
        {QStringLiteral("Beachday"), QStringLiteral("beachday")},
        {QStringLiteral("Slicey Heallow"), QStringLiteral("slicey-heallow")},
        {QStringLiteral("Creepster"), QStringLiteral("creepster")},
        {QStringLiteral("Bangers"), QStringLiteral("bangers")},
    };
}

QVector<IdFontEntry> fontMemeFonts()
{
    // Rotulación de cómic y display. La descarga usa id numérico + slug.
    // El servidor exige Referer de la propia ficha de la fuente.
    return {
        {QStringLiteral("Bangers"), 202578, QStringLiteral("bangers")},
        {QStringLiteral("Komika Text"), 2025, QStringLiteral("komika-text")},
        {QStringLiteral("Action Man"), 2087, QStringLiteral("action-man")},
        {QStringLiteral("Komika Title"), 2026, QStringLiteral("komika-title")},
        {QStringLiteral("Badaboom BB"), 3453, QStringLiteral("badaboom-bb")},
        {QStringLiteral("Digital Strip"), 2817, QStringLiteral("digital-strip")},
        {QStringLiteral("Manga Temple"), 1229, QStringLiteral("manga-temple")},
        {QStringLiteral("Adam Warren Pro"), 15267, QStringLiteral("adam-warren-pro")},
        {QStringLiteral("SF Cartoonist Hand"), 200376, QStringLiteral("sf-cartoonist-hand")},
        {QStringLiteral("VTC Letterer Pro"), 2980, QStringLiteral("vtc-letterer-pro")},
        {QStringLiteral("Xtradex"), 361217, QStringLiteral("xtradex")},
    };
}

QVector<IdFontEntry> fonteskFonts()
{
    // Rotulación de cómic. Descarga por id numérico; exige Referer de la ficha.
    return {
        {QStringLiteral("Bad Comic"), 64331, QStringLiteral("bad-comic")},
        {QStringLiteral("Cat Comic"), 133512, QStringLiteral("cat-comic")},
        {QStringLiteral("Comic Art"), 97599, QStringLiteral("comic-art")},
        {QStringLiteral("Comic Boom"), 89761, QStringLiteral("comic-boom")},
        {QStringLiteral("Comic Cat"), 57704, QStringLiteral("comic-cat")},
        {QStringLiteral("Comic Cheese"), 108061, QStringLiteral("comic-cheese")},
        {QStringLiteral("Comic Hero"), 103327, QStringLiteral("comic-hero")},
        {QStringLiteral("Comic Lemon"), 108068, QStringLiteral("comic-lemon")},
        {QStringLiteral("Comic Mono"), 49819, QStringLiteral("comic-mono")},
        {QStringLiteral("Comic Shark"), 46687, QStringLiteral("comic-shark")},
    };
}

QVector<OnlineFontEntry> freeFontZoneFonts()
{
    // API pública: /file/download/<slug>/ devuelve ZIP/TTF. Licencia por fuente.
    return {
        {QStringLiteral("Bangers"), QStringLiteral("bangers")},
        {QStringLiteral("Komika Axis"), QStringLiteral("komika-axis")},
        {QStringLiteral("Anime Ace"), QStringLiteral("anime-ace")},
        {QStringLiteral("Wild Words"), QStringLiteral("wild-words")},
        {QStringLiteral("Obelix Pro"), QStringLiteral("obelix-pro")},
        {QStringLiteral("Komika Title"), QStringLiteral("komika-title")},
        {QStringLiteral("Digital Strip"), QStringLiteral("digital-strip")},
        {QStringLiteral("Manga Temple"), QStringLiteral("manga-temple")},
        {QStringLiteral("Badaboom BB"), QStringLiteral("badaboom-bb")},
        {QStringLiteral("Action Man"), QStringLiteral("action-man")},
    };
}

QVector<OnlineFontEntry> fontGetFonts()
{
    // ZIP por slug: dl.fontget.com/<a>/<b>/<slug>/<slug>.zip
    return {
        {QStringLiteral("Bangers"), QStringLiteral("bangers")},
        {QStringLiteral("Komika Axis"), QStringLiteral("komika-axis")},
        {QStringLiteral("Komika Text"), QStringLiteral("komika-text")},
        {QStringLiteral("Komika Hand"), QStringLiteral("komika-hand")},
        {QStringLiteral("Action Comics"), QStringLiteral("action-comics")},
        {QStringLiteral("Badaboom BB"), QStringLiteral("badaboom-bb")},
        {QStringLiteral("Anime Ace"), QStringLiteral("anime-ace")},
        {QStringLiteral("Digital Strip"), QStringLiteral("digital-strip")},
        {QStringLiteral("Manga Temple"), QStringLiteral("manga-temple")},
        {QStringLiteral("Toonish"), QStringLiteral("toonish")},
        {QStringLiteral("Xtradex"), QStringLiteral("xtradex")},
    };
}

QVector<OnlineFontEntry> fontDownloadFonts()
{
    // ZIP por slug: font.download/dl/font/<slug>.zip
    return {
        {QStringLiteral("Bangers"), QStringLiteral("bangers")},
        {QStringLiteral("Komika Axis"), QStringLiteral("komika-axis")},
        {QStringLiteral("Komika Text"), QStringLiteral("komika-text")},
        {QStringLiteral("Komika Hand"), QStringLiteral("komika-hand")},
        {QStringLiteral("Badaboom BB"), QStringLiteral("badaboom-bb")},
        {QStringLiteral("Anime Ace"), QStringLiteral("anime-ace")},
        {QStringLiteral("Digital Strip"), QStringLiteral("digital-strip")},
        {QStringLiteral("Manga Temple"), QStringLiteral("manga-temple")},
        {QStringLiteral("Action Man"), QStringLiteral("action-man")},
        {QStringLiteral("Toonish"), QStringLiteral("toonish")},
        {QStringLiteral("Xtradex"), QStringLiteral("xtradex")},
    };
}

QVector<OnlineFontEntry> fontSpaceFonts()
{
    // FontSpace: selección de rotulación de cómic y manga. El slug es el
    // código de familia del enlace /get/family/<code> de su ficha.
    return {
        {QStringLiteral("Anime Ace"), QStringLiteral("ojry")},
        {QStringLiteral("Anime Ace 2.0 BB"), QStringLiteral("pwjm")},
        {QStringLiteral("Manga Temple"), QStringLiteral("1lww")},
        {QStringLiteral("Manga Speak"), QStringLiteral("3x0j")},
        {QStringLiteral("Manga"), QStringLiteral("l3qom")},
        {QStringLiteral("Takezo"), QStringLiteral("dwlyr")},
        {QStringLiteral("Alexander Lettering"), QStringLiteral("gr0p9")},
        {QStringLiteral("In-House Edition"), QStringLiteral("0dq7n")},
        {QStringLiteral("Wyld Stallyns"), QStringLiteral("97jlr")},
        {QStringLiteral("Comic Book Commando"), QStringLiteral("2pwz9")},
        {QStringLiteral("Action Man"), QStringLiteral("0dqpn")},
        {QStringLiteral("Excelsior Comics"), QStringLiteral("negzj")},
        {QStringLiteral("PW Cartoonist"), QStringLiteral("ne9nq")},
        {QStringLiteral("Bubble Sans"), QStringLiteral("2edjd")},
        {QStringLiteral("Cartoon Comic"), QStringLiteral("yelw9")},
        {QStringLiteral("Cartoon Fun"), QStringLiteral("3wgw1")},
        {QStringLiteral("Cartoon Town"), QStringLiteral("n6489")},
        {QStringLiteral("Comic Beacon"), QStringLiteral("l6dpj")},
        {QStringLiteral("Comic Book"), QStringLiteral("1l4po")},
        {QStringLiteral("Comic Boom"), QStringLiteral("mqmwz")},
        {QStringLiteral("Comic Cheese"), QStringLiteral("peg1p")},
        {QStringLiteral("Comic Craft"), QStringLiteral("ngd9w")},
        {QStringLiteral("Comic Gecko"), QStringLiteral("3lg49")},
        {QStringLiteral("Comic Lemon"), QStringLiteral("894d2")},
        {QStringLiteral("Comic Panels"), QStringLiteral("yjjnn")},
        {QStringLiteral("Comic Story"), QStringLiteral("q19jp")},
        {QStringLiteral("Comic Strip"), QStringLiteral("g7731")},
        {QStringLiteral("Comic Toon"), QStringLiteral("9zdzr")},
        {QStringLiteral("Wicked Mouse"), QStringLiteral("3egmj")},
        {QStringLiteral("Super Cartoon"), QStringLiteral("ngpe7")},
        {QStringLiteral("Super Crown"), QStringLiteral("6nwen")},
        {QStringLiteral("Gretoon"), QStringLiteral("x1j6")},
        {QStringLiteral("American Captain"), QStringLiteral("909r")},
        {QStringLiteral("American Purpose"), QStringLiteral("e13m")},
        {QStringLiteral("Fujimoto"), QStringLiteral("e31lj")},
        {QStringLiteral("Kiyomori"), QStringLiteral("p0ynw")},
        {QStringLiteral("Katsuha"), QStringLiteral("e34md")},
        {QStringLiteral("Miyukatsu"), QStringLiteral("069ln")},
        {QStringLiteral("Hiraikana"), QStringLiteral("2wjmj")},
        {QStringLiteral("QR Ames Beta"), QStringLiteral("6d0jp")},
        {QStringLiteral("BULKY BOOK"), QStringLiteral("lx79n")},
        {QStringLiteral("Bubble Sans X"), QStringLiteral("8l684")},
        {QStringLiteral("CARTOON ANIMATION"), QStringLiteral("px674")},
        {QStringLiteral("CARTOON IDOL"), QStringLiteral("dpon8")},
        {QStringLiteral("CLASSICAL LETTERING"), QStringLiteral("p6d9m")},
        {QStringLiteral("Cartoon Box"), QStringLiteral("op0m1")},
        {QStringLiteral("Cartoon Freak"), QStringLiteral("y6d63")},
        {QStringLiteral("Cartoon Gresik"), QStringLiteral("nw33q")},
        {QStringLiteral("Cartoon Madness"), QStringLiteral("qdp6q")},
        {QStringLiteral("Cartoon Paradise"), QStringLiteral("qd9dr")},
        {QStringLiteral("Cartoon Shadow"), QStringLiteral("y6eje")},
        {QStringLiteral("Cartoon Silhouettes"), QStringLiteral("lz41")},
        {QStringLiteral("Cartoon Splash"), QStringLiteral("ngo0q")},
        {QStringLiteral("Chalk Hand Lettering Shaded"), QStringLiteral("wll3d")},
        {QStringLiteral("Comic Boom Elements"), QStringLiteral("ye28x")},
        {QStringLiteral("Comic Jungle"), QStringLiteral("qowzx")},
        {QStringLiteral("Comic Kids"), QStringLiteral("yg6l3")},
        {QStringLiteral("Comic Kocax"), QStringLiteral("yz2y3")},
        {QStringLiteral("Comic Queens"), QStringLiteral("dpx8g")},
        {QStringLiteral("Comic Roasting"), QStringLiteral("2wm4r")},
        {QStringLiteral("Curvy Thins"), QStringLiteral("7178j")},
        {QStringLiteral("Freaky Comment Balloons LT"), QStringLiteral("pejp")},
        {QStringLiteral("Iniya Display"), QStringLiteral("y1er9")},
        {QStringLiteral("Jambro"), QStringLiteral("27odj")},
        {QStringLiteral("Jojomix"), QStringLiteral("mox2")},
        {QStringLiteral("Kaindra"), QStringLiteral("jz6jw")},
        {QStringLiteral("Kurato"), QStringLiteral("346l9")},
        {QStringLiteral("Lettering"), QStringLiteral("dgm8r")},
        {QStringLiteral("Lollipop Lettering"), QStringLiteral("01pn")},
        {QStringLiteral("Material Lettering"), QStringLiteral("z7o0x")},
        {QStringLiteral("Melon"), QStringLiteral("loy4j")},
        {QStringLiteral("Polygon Party"), QStringLiteral("e2gm0")},
        {QStringLiteral("Rainbow Paper"), QStringLiteral("7287w")},
        {QStringLiteral("Skatone"), QStringLiteral("logon")},
        {QStringLiteral("The Last Shuriken Rough"), QStringLiteral("1ye9o")},
        {QStringLiteral("Vintage Lettering"), QStringLiteral("24oxw")},
        {QStringLiteral("Vtks Lettering"), QStringLiteral("pqedm")},
        {QStringLiteral("Zenzai Itacha"), QStringLiteral("wl4gd")},
    };
}

QVector<OpenRepoFontEntry> gitHubFonts()
{
    return {
        {QStringLiteral("OpenDyslexic"), QStringLiteral("antijingoist"),
         QStringLiteral("opendyslexic"), QStringLiteral("master")},
        {QStringLiteral("Atkinson Hyperlegible"), QStringLiteral("googlefonts"),
         QStringLiteral("atkinson-hyperlegible"), QStringLiteral("main")},
    };
}

QVector<RepoFontEntry> velvetyneFonts()
{
    return {
        {QStringLiteral("Daubenton"), QStringLiteral("Daubenton")},
        {QStringLiteral("Boeticher"), QStringLiteral("Boeticher")},
        {QStringLiteral("Format 1452"), QStringLiteral("Format_1452")},
        {QStringLiteral("Victorianna"), QStringLiteral("Victorianna")},
        {QStringLiteral("Mourier"), QStringLiteral("Mourier")},
        {QStringLiteral("Lment"), QStringLiteral("Lment_")},
        {QStringLiteral("Trickster"), QStringLiteral("Trickster")},
        {QStringLiteral("Typefesse"), QStringLiteral("Typefesse")},
    };
}

QVector<RepoFontEntry> collletttivoFonts()
{
    return {
        {QStringLiteral("Absans"), QStringLiteral("absans")},
        {QStringLiteral("Apfel Grotezk"), QStringLiteral("apfel-grotezk")},
        {QStringLiteral("Aujournuit"), QStringLiteral("aujournuit")},
        {QStringLiteral("Borges"), QStringLiteral("borges")},
        {QStringLiteral("Coconat"), QStringLiteral("coconat")},
        {QStringLiteral("Halibut"), QStringLiteral("halibut")},
        {QStringLiteral("Mattone"), QStringLiteral("mattone")},
        {QStringLiteral("Ortica"), QStringLiteral("ortica")},
    };
}

QVector<DaFontEntry> daFontEntries()
{
    return {
        {QStringLiteral("Anime Ace"), QStringLiteral("anime_ace_bb")},
        {QStringLiteral("Wild Words"), QStringLiteral("wild_words")},
        {QStringLiteral("Annie Letter"), QStringLiteral("annie_letter")},
        {QStringLiteral("Digital Strip"), QStringLiteral("digital_strip")},
        {QStringLiteral("Komika Text"), QStringLiteral("komika_text")},
        {QStringLiteral("CCDave Gibbons"), QStringLiteral("ccdave_gibbons")},
        {QStringLiteral("Comicrazy"), QStringLiteral("comicrazy")},
        {QStringLiteral("Bangers Smash"), QStringLiteral("bangers_smash")},
        {QStringLiteral("Captain Comic"), QStringLiteral("captain_comic")},
        {QStringLiteral("Expressway"), QStringLiteral("expressway")},
        {QStringLiteral("Xtradex"), QStringLiteral("xtradex")},
    };
}

QStringList fontSquirrelSlugs()
{
    return {
        QStringLiteral("komika-text"),
        QStringLiteral("vollkorn"),
        QStringLiteral("delius"),
        QStringLiteral("handlee"),
        QStringLiteral("caveat"),
        QStringLiteral("indie-flower"),
        QStringLiteral("architects-daughter"),
        QStringLiteral("kalam"),
        QStringLiteral("pompiere"),
        QStringLiteral("short-stack"),
        QStringLiteral("passion-one"),
        QStringLiteral("permanent-marker"),
        QStringLiteral("luckiest-guy"),
        QStringLiteral("bungee"),
        QStringLiteral("titan-one"),
        QStringLiteral("boogaloo"),
        QStringLiteral("sniglet"),
        QStringLiteral("pacifico"),
        QStringLiteral("bubblegum-sans"),
    };
}

QString onlineFontsDirectory()
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty())
        base = QDir::tempPath() + QStringLiteral("/editortrad");
    return base + QStringLiteral("/online-fonts");
}

QStringList onlineFontsDirectories(const QStringList &providers)
{
    QStringList directories;
    const QString root = onlineFontsDirectory();
    for (const FontProvider &provider : fontProviders()) {
        if (!providers.contains(provider.id))
            continue;
        const QDir dir(root + QLatin1Char('/') + provider.id);
        if (!dir.exists())
            continue;
        if (dir.entryList({QStringLiteral("*.ttf"), QStringLiteral("*.otf"),
                           QStringLiteral("*.ttc")},
                          QDir::Files, QDir::Name)
                .isEmpty())
            continue;
        directories << dir.absolutePath();
    }
    return directories;
}

QString ttfUrlFromCss(const QByteArray &css)
{
    static const QRegularExpression pattern(
        QStringLiteral("url\\((https://[^)]+\\.ttf)\\)"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = pattern.match(QString::fromUtf8(css));
    return match.hasMatch() ? match.captured(1) : QString();
}

int ensureOnlineFonts(const QString &directory, const QStringList &providers, QString *error,
                      int *downloaded, bool includeCjk)
{
    if (downloaded)
        *downloaded = 0;
    if (providers.isEmpty()) {
        if (error)
            *error = QCoreApplication::translate("OnlineFonts",
                                                 "No hay ningún sitio de tipografías activo. "
                                                 "Actívalo en Ajustes → Tipografías.");
        return 0;
    }
    const auto uses = [&providers](const char *id) {
        return providers.contains(QString::fromLatin1(id));
    };
    QDir dir(directory);
    if (!dir.mkpath(QStringLiteral("."))) {
        if (error)
            *error = QCoreApplication::translate("OnlineFonts",
                                                 "No se pudo crear la carpeta %1.")
                         .arg(QDir::toNativeSeparators(directory));
        return 0;
    }

    int available = 0;
    int fetched = 0;

    // Cada sitio guarda lo suyo en su propia subcarpeta. Así, al desmarcar un
    // sitio, sus fuentes ya descargadas dejan de leerse: no basta con no volver
    // a bajarlas, porque el comparador lee todo lo que hay en la carpeta.
    // Cuántas descargas a la vez: lo decide la RAM libre del equipo.
    const int workers = parallelDownloads();
    QElapsedTimer clock;
    clock.start();

    const auto providerDir = [&directory](const QString &id) {
        const QString path = directory + QLatin1Char('/') + id;
        QDir().mkpath(path);
        return QDir(path);
    };

    // --- Google Fonts: primero la hoja CSS de cada familia, en paralelo, y
    // después el .ttf que indica cada hoja, también en paralelo.
    if (uses("google")) {
        const QDir dir = providerDir(QStringLiteral("google"));
        QStringList wanted = onlineFontFamilies();
        if (includeCjk)
            wanted += onlineCjkFontFamilies();
        QStringList missing;
        for (const QString &family : wanted) {
            if (QFileInfo(dir.filePath(family + QStringLiteral(".ttf"))).size()
                >= kMinimumFontBytes)
                ++available;
            else
                missing << family;
        }
        if (!missing.isEmpty()) {
            QVector<QUrl> cssUrls;
            for (const QString &family : missing)
                cssUrls << QUrl(QStringLiteral("https://fonts.googleapis.com/css2?family=%1&display=swap")
                                    .arg(QString::fromLatin1(QUrl::toPercentEncoding(family))));
            const QVector<FetchItem> sheets = fetchBatch(cssUrls, workers);
            QVector<QUrl> fontUrls;
            QStringList fontFamilies;
            for (int i = 0; i < missing.size(); ++i) {
                const QString ttf = ttfUrlFromCss(sheets.at(i).data);
                if (ttf.isEmpty()) {
                    if (error && error->isEmpty())
                        *error = QCoreApplication::translate(
                                     "OnlineFonts", "No se pudo leer la hoja de %1: %2")
                                     .arg(missing.at(i), sheets.at(i).error.isEmpty()
                                                             ? QStringLiteral("sin URL")
                                                             : sheets.at(i).error);
                    continue;
                }
                fontUrls << QUrl(ttf);
                fontFamilies << missing.at(i);
            }
            const QVector<FetchItem> fonts = fetchBatch(fontUrls, workers);
            for (int i = 0; i < fonts.size(); ++i) {
                if (!looksLikeFont(fonts.at(i).data)) {
                    if (error && error->isEmpty())
                        *error = QCoreApplication::translate(
                                     "OnlineFonts", "No se pudo descargar %1: %2")
                                     .arg(fontFamilies.at(i), fonts.at(i).error.isEmpty()
                                                                  ? QStringLiteral("archivo vacío")
                                                                  : fonts.at(i).error);
                    continue;
                }
                if (!saveFile(dir.filePath(fontFamilies.at(i) + QStringLiteral(".ttf")),
                               fonts.at(i).data))
                    continue;
                ++available;
                ++fetched;
            }
        }
    }

    // --- Fontsource: TTF del archivo abierto, servido por jsDelivr.
    if (uses("fontsource")) {
        const QDir dir = providerDir(QStringLiteral("fontsource"));
        QVector<QUrl> urls;
        QStringList families;
        QStringList targets;
        for (const OnlineFontEntry &entry : fontSourceFonts()) {
            const QString target = dir.filePath(QStringLiteral("fontsource-") + entry.slug
                                                + QStringLiteral(".ttf"));
            if (QFileInfo(target).size() >= kMinimumFontBytes) {
                ++available;
                continue;
            }
            urls << QUrl(QStringLiteral("https://cdn.jsdelivr.net/fontsource/fonts/%1@latest/latin-400-normal.ttf")
                             .arg(entry.slug));
            families << entry.family;
            targets << target;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers);
        for (int i = 0; i < results.size(); ++i) {
            if (!looksLikeFont(results.at(i).data)) {
                if (error && error->isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            if (!saveFile(targets.at(i), results.at(i).data))
                continue;
            ++available;
            ++fetched;
        }
    }

    // --- Fontshare: ZIP oficial de la fundición; gratis, pero no es OFL.
    if (uses("fontshare")) {
        const QDir dir = providerDir(QStringLiteral("fontshare"));
        QVector<QUrl> urls;
        QStringList families;
        QStringList markers;
        for (const OnlineFontEntry &entry : fontShareFonts()) {
            const QString marker = QStringLiteral("fontshare-") + entry.slug;
            const int done = zipDoneCount(dir, marker);
            if (done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            urls << QUrl(QStringLiteral("https://api.fontshare.com/v2/fonts/download/%1/zip")
                             .arg(entry.slug));
            families << entry.family;
            markers << marker;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &zip = results.at(i).data;
            if (zip.size() < kMinimumFontBytes) {
                if (error && error->isEmpty() && !results.at(i).error.isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            QString extractError;
            const int copied = extractZipFonts(zip, dir.path(), &extractError, true);
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                available += copied;
                fetched += copied;
            } else if (error && error->isEmpty() && !extractError.isEmpty()) {
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo extraer %1: %2")
                             .arg(families.at(i), extractError);
            }
        }
    }

    // --- Open Font Library: ZIP por familia desde su API pública.
    if (uses("openfontlibrary")) {
        const QDir dir = providerDir(QStringLiteral("openfontlibrary"));
        QVector<QUrl> urls;
        QStringList families;
        QStringList markers;
        for (const OnlineFontEntry &entry : openFontLibraryFonts()) {
            const QString marker = QStringLiteral("ofl-") + entry.slug;
            const int done = zipDoneCount(dir, marker);
            if (done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            urls << QUrl(QStringLiteral("https://fontlibrary.org/api/catalogue/%1/download")
                             .arg(entry.slug));
            families << entry.family;
            markers << marker;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &zip = results.at(i).data;
            if (zip.size() < kMinimumFontBytes) {
                if (error && error->isEmpty() && !results.at(i).error.isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            QString extractError;
            const int copied = extractZipFonts(zip, dir.path(), &extractError, true,
                                               QStringLiteral("openfontlibrary-") + markers.at(i).mid(4));
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                available += copied;
                fetched += copied;
            } else if (error && error->isEmpty() && !extractError.isEmpty()) {
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo extraer %1: %2")
                             .arg(families.at(i), extractError);
            }
        }
    }

    // --- FontPicnic: TTF directo de su archivo abierto.
    if (uses("fontpicnic")) {
        const QDir dir = providerDir(QStringLiteral("fontpicnic"));
        QVector<QUrl> urls;
        QStringList families;
        QStringList targets;
        for (const OnlineFontEntry &entry : fontPicnicFonts()) {
            const QString target =
                dir.filePath(QStringLiteral("fontpicnic-") + entry.slug + QStringLiteral(".ttf"));
            if (QFileInfo(target).size() >= kMinimumFontBytes) {
                ++available;
                continue;
            }
            urls << QUrl(QStringLiteral("https://fontpicnic.com/fonts/%1/%2")
                             .arg(entry.slug, entry.file));
            families << entry.family;
            targets << target;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers);
        for (int i = 0; i < results.size(); ++i) {
            if (!looksLikeFont(results.at(i).data)) {
                if (error && error->isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            if (!saveFile(targets.at(i), results.at(i).data))
                continue;
            ++available;
            ++fetched;
        }
    }

    // --- Velvetyne y Collletttivo: ZIP del repositorio oficial de GitHub.
    struct RepoSource {
        const char *provider;
        const char *owner;
        const char *branch;
    };
    const RepoSource repoSources[] = {
        {"velvetyne", "velvetyne", "master"},
        {"collletttivo", "collletttivo", "main"},
    };
    for (const RepoSource &source : repoSources) {
        if (!uses(source.provider))
            continue;
        const QString providerId = QString::fromLatin1(source.provider);
        const QDir dir = providerDir(QString::fromLatin1(source.provider));
        const QVector<RepoFontEntry> entries =
            providerId == QStringLiteral("velvetyne") ? velvetyneFonts() : collletttivoFonts();
        QVector<QUrl> urls;
        QStringList families;
        QStringList markers;
        for (const RepoFontEntry &entry : entries) {
            const QString marker = providerId + QLatin1Char('-') + entry.repo;
            const int done = zipDoneCount(dir, marker);
            if (done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            urls << QUrl(QStringLiteral("https://github.com/%1/%2/archive/refs/heads/%3.zip")
                             .arg(QString::fromLatin1(source.owner), entry.repo,
                                  QString::fromLatin1(source.branch)));
            families << entry.family;
            markers << marker;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &zip = results.at(i).data;
            if (zip.size() < kMinimumFontBytes) {
                if (error && error->isEmpty() && !results.at(i).error.isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            QString extractError;
            // La licencia viaja dentro del ZIP; se copia con las fuentes.
            int copied = extractZipFonts(zip, dir.path(), &extractError, true, markers.at(i));
            // Algunos repositorios solo publican OTF: se acepta como respaldo.
            if (copied == 0)
                copied = extractZipFonts(zip, dir.path(), &extractError, false, markers.at(i));
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                available += copied;
                fetched += copied;
            } else if (error && error->isEmpty() && !extractError.isEmpty()) {
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo extraer %1: %2")
                             .arg(families.at(i), extractError);
            }
        }
    }

    // --- DaFont: ZIP por slug. Licencia por fuente: revisar cada ficha.
    if (uses("dafont")) {
        const QDir dir = providerDir(QStringLiteral("dafont"));
        QVector<QUrl> urls;
        QStringList families;
        QStringList markers;
        for (const DaFontEntry &entry : daFontEntries()) {
            const int done = zipDoneCount(dir, entry.slug);
            if (fontFileExists(dir, entry.family) || done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            urls << QUrl(QStringLiteral("https://dl.dafont.com/dl/?f=%1").arg(entry.slug));
            families << entry.family;
            markers << entry.slug;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &zip = results.at(i).data;
            if (zip.size() < kMinimumFontBytes) {
                // Si el slug ya existe con otro nombre, no forzamos: es un aviso.
                if (error && error->isEmpty() && !results.at(i).error.isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            QString extractError;
            const int copied = extractZipFonts(zip, dir.path(), &extractError);
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                ++available;
                fetched += copied;
            } else if (error && error->isEmpty() && !extractError.isEmpty()) {
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo extraer %1: %2")
                             .arg(families.at(i), extractError);
            }
        }
    }

    // --- 1001 Fonts: ZIP por fuente. La licencia es propia de cada una.
    if (uses("1001fonts")) {
        const QDir dir = providerDir(QStringLiteral("1001fonts"));
        QVector<QUrl> urls;
        QStringList families;
        QStringList markers;
        for (const OnlineFontEntry &entry : oneThousandOneFonts()) {
            const QString marker = QStringLiteral("1001fonts-") + entry.slug;
            const int done = zipDoneCount(dir, marker);
            if (done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            urls << QUrl(QStringLiteral("https://www.1001fonts.com/download/%1.zip")
                             .arg(entry.slug));
            families << entry.family;
            markers << marker;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &zip = results.at(i).data;
            if (zip.size() < kMinimumFontBytes) {
                if (error && error->isEmpty() && !results.at(i).error.isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            QString extractError;
            const int copied = extractZipFonts(zip, dir.path(), &extractError, false,
                                               markers.at(i));
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                available += copied;
                fetched += copied;
            } else if (error && error->isEmpty() && !extractError.isEmpty()) {
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo extraer %1: %2")
                             .arg(families.at(i), extractError);
            }
        }
    }

    // --- GitHub: ZIP de la rama oficial de cada repositorio abierto.
    if (uses("github")) {
        const QDir dir = providerDir(QStringLiteral("github"));
        QVector<QUrl> urls;
        QStringList families;
        QStringList markers;
        for (const OpenRepoFontEntry &entry : gitHubFonts()) {
            const QString marker = QStringLiteral("github-") + entry.repo;
            const int done = zipDoneCount(dir, marker);
            if (done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            urls << QUrl(QStringLiteral("https://github.com/%1/%2/archive/refs/heads/%3.zip")
                             .arg(entry.owner, entry.repo, entry.branch));
            families << entry.family;
            markers << marker;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &zip = results.at(i).data;
            if (zip.size() < kMinimumFontBytes) {
                if (error && error->isEmpty() && !results.at(i).error.isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            QString extractError;
            int copied = extractZipFonts(zip, dir.path(), &extractError, true, markers.at(i));
            if (copied == 0)
                copied = extractZipFonts(zip, dir.path(), &extractError, false, markers.at(i));
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                available += copied;
                fetched += copied;
            } else if (error && error->isEmpty() && !extractError.isEmpty()) {
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo extraer %1: %2")
                             .arg(families.at(i), extractError);
            }
        }
    }

    // --- FontMeme: ZIP por id+slug. Licencia por fuente.
    if (uses("fontmeme")) {
        const QDir dir = providerDir(QStringLiteral("fontmeme"));
        QVector<QUrl> urls;
        QVector<QUrl> referers;
        QStringList families;
        QStringList markers;
        for (const IdFontEntry &entry : fontMemeFonts()) {
            const QString marker = QStringLiteral("fontmeme-") + entry.slug;
            const int done = zipDoneCount(dir, marker);
            if (done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            urls << QUrl(QStringLiteral("https://fontmeme.com/fonts/download/%1/%2.zip")
                             .arg(entry.id).arg(entry.slug));
            referers << QUrl(QStringLiteral("https://fontmeme.com/fonts/%1-font/").arg(entry.slug));
            families << entry.family;
            markers << marker;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers, referers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &zip = results.at(i).data;
            if (zip.size() < kMinimumFontBytes) {
                if (error && error->isEmpty() && !results.at(i).error.isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            QString extractError;
            const int copied = extractZipFonts(zip, dir.path(), &extractError, false, markers.at(i));
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                available += copied;
                fetched += copied;
            } else if (error && error->isEmpty() && !extractError.isEmpty()) {
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo extraer %1: %2")
                             .arg(families.at(i), extractError);
            }
        }
    }

    // --- Fontesk: ZIP por id; exige Referer de la ficha.
    if (uses("fontesk")) {
        const QDir dir = providerDir(QStringLiteral("fontesk"));
        QVector<QUrl> urls;
        QVector<QUrl> referers;
        QStringList families;
        QStringList markers;
        for (const IdFontEntry &entry : fonteskFonts()) {
            const QString marker = QStringLiteral("fontesk-") + entry.slug;
            const int done = zipDoneCount(dir, marker);
            if (done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            urls << QUrl(QStringLiteral("https://fontesk.com/download/%1/").arg(entry.id));
            referers << QUrl(QStringLiteral("https://fontesk.com/%1-font/").arg(entry.slug));
            families << entry.family;
            markers << marker;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers, referers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &zip = results.at(i).data;
            if (zip.size() < kMinimumFontBytes) {
                if (error && error->isEmpty() && !results.at(i).error.isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            QString extractError;
            const int copied = extractZipFonts(zip, dir.path(), &extractError, false, markers.at(i));
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                available += copied;
                fetched += copied;
            } else if (error && error->isEmpty() && !extractError.isEmpty()) {
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo extraer %1: %2")
                             .arg(families.at(i), extractError);
            }
        }
    }

    // --- FreeFontZone: ZIP/TTF por slug desde su API pública.
    if (uses("freefontzone")) {
        const QDir dir = providerDir(QStringLiteral("freefontzone"));
        QVector<QUrl> urls;
        QStringList families;
        QStringList markers;
        for (const OnlineFontEntry &entry : freeFontZoneFonts()) {
            const QString marker = QStringLiteral("freefontzone-") + entry.slug;
            const int done = zipDoneCount(dir, marker);
            if (done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            urls << QUrl(QStringLiteral("https://api.freefontzone.com/file/download/%1/")
                             .arg(entry.slug));
            families << entry.family;
            markers << marker;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &data = results.at(i).data;
            if (data.size() < kMinimumFontBytes) {
                if (error && error->isEmpty() && !results.at(i).error.isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            if (looksLikeFont(data)) {
                const QString target = dir.filePath(markers.at(i) + QStringLiteral(".ttf"));
                if (saveFile(target, data)) {
                    markZipDone(dir, markers.at(i), 1);
                    ++available;
                    ++fetched;
                }
                continue;
            }
            QString extractError;
            const int copied = extractZipFonts(data, dir.path(), &extractError, false, markers.at(i));
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                available += copied;
                fetched += copied;
            } else if (error && error->isEmpty() && !extractError.isEmpty()) {
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo extraer %1: %2")
                             .arg(families.at(i), extractError);
            }
        }
    }

    // --- FontGet: ZIP por slug (dl.fontget.com/a/b/slug/slug.zip).
    if (uses("fontget")) {
        const QDir dir = providerDir(QStringLiteral("fontget"));
        QVector<QUrl> urls;
        QStringList families;
        QStringList markers;
        for (const OnlineFontEntry &entry : fontGetFonts()) {
            const QString marker = QStringLiteral("fontget-") + entry.slug;
            const int done = zipDoneCount(dir, marker);
            if (done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            const QString s = entry.slug;
            const QString a = s.left(1);
            const QString b = s.size() > 1 ? s.mid(1, 1) : a;
            urls << QUrl(QStringLiteral("https://dl.fontget.com/%1/%2/%3/%3.zip")
                             .arg(a, b, s));
            families << entry.family;
            markers << marker;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &zip = results.at(i).data;
            if (zip.size() < kMinimumFontBytes) {
                if (error && error->isEmpty() && !results.at(i).error.isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            QString extractError;
            const int copied = extractZipFonts(zip, dir.path(), &extractError, false, markers.at(i));
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                available += copied;
                fetched += copied;
            } else if (error && error->isEmpty() && !extractError.isEmpty()) {
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo extraer %1: %2")
                             .arg(families.at(i), extractError);
            }
        }
    }

    // --- font.download: ZIP por slug.
    if (uses("fontdownload")) {
        const QDir dir = providerDir(QStringLiteral("fontdownload"));
        QVector<QUrl> urls;
        QStringList families;
        QStringList markers;
        for (const OnlineFontEntry &entry : fontDownloadFonts()) {
            const QString marker = QStringLiteral("fontdownload-") + entry.slug;
            const int done = zipDoneCount(dir, marker);
            if (done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            urls << QUrl(QStringLiteral("https://font.download/dl/font/%1.zip").arg(entry.slug));
            families << entry.family;
            markers << marker;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &zip = results.at(i).data;
            if (zip.size() < kMinimumFontBytes) {
                if (error && error->isEmpty() && !results.at(i).error.isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            QString extractError;
            const int copied = extractZipFonts(zip, dir.path(), &extractError, false, markers.at(i));
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                available += copied;
                fetched += copied;
            } else if (error && error->isEmpty() && !extractError.isEmpty()) {
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo extraer %1: %2")
                             .arg(families.at(i), extractError);
            }
        }
    }

    // --- FontSpace: ZIP por código de familia; exige Referer del sitio.
    if (uses("fontspace")) {
        const QDir dir = providerDir(QStringLiteral("fontspace"));
        QVector<QUrl> urls;
        QVector<QUrl> referers;
        QStringList families;
        QStringList markers;
        for (const OnlineFontEntry &entry : fontSpaceFonts()) {
            const QString marker = QStringLiteral("fontspace-") + entry.slug;
            const int done = zipDoneCount(dir, marker);
            if (done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            urls << QUrl(QStringLiteral("https://www.fontspace.com/get/family/%1").arg(entry.slug));
            referers << QUrl(QStringLiteral("https://www.fontspace.com/"));
            families << entry.family;
            markers << marker;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers, referers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &zip = results.at(i).data;
            if (zip.size() < kMinimumFontBytes) {
                if (error && error->isEmpty() && !results.at(i).error.isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(families.at(i), results.at(i).error);
                continue;
            }
            QString extractError;
            const int copied = extractZipFonts(zip, dir.path(), &extractError, false, markers.at(i));
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                available += copied;
                fetched += copied;
            } else if (error && error->isEmpty() && !extractError.isEmpty()) {
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo extraer %1: %2")
                             .arg(families.at(i), extractError);
            }
        }
    }

    // --- Font Squirrel: ZIP por slug, verificado para uso comercial.
    if (uses("fontsquirrel")) {
        const QDir dir = providerDir(QStringLiteral("fontsquirrel"));
        QVector<QUrl> urls;
        QStringList families;
        QStringList markers;
        for (const QString &slug : fontSquirrelSlugs()) {
            const int done = zipDoneCount(dir, slug);
            if (done >= 0) {
                available += done > 0 ? done : 1;
                continue;
            }
            urls << QUrl(QStringLiteral("https://www.fontsquirrel.com/fonts/download/%1").arg(slug));
            families << slug;
            markers << slug;
        }
        const QVector<FetchItem> results = fetchBatch(urls, workers);
        for (int i = 0; i < results.size(); ++i) {
            const QByteArray &zip = results.at(i).data;
            if (zip.size() < kMinimumFontBytes)
                continue;
            QString extractError;
            const int copied = extractZipFonts(zip, dir.path(), &extractError);
            if (copied > 0) {
                markZipDone(dir, markers.at(i), copied);
                available += copied;
                fetched += copied;
            }
        }
    }

    // Official open-source foundries: direct TTF files and their licenses.
    struct FoundryFont {
        const char *file;
        const char *url;
        const char *licenseFile;
        const char *licenseUrl;
    };
    const FoundryFont foundryFonts[] = {
        {"league-Blackout-Midnight.ttf", "https://raw.githubusercontent.com/theleagueof/blackout/master/Blackout%20Midnight.ttf",
         "league-Blackout-OFL.txt", "https://raw.githubusercontent.com/theleagueof/blackout/master/Open%20Font%20License.markdown"},
        {"league-Blackout-Sunrise.ttf", "https://raw.githubusercontent.com/theleagueof/blackout/master/Blackout%20Sunrise.ttf",
         "league-Blackout-OFL.txt", "https://raw.githubusercontent.com/theleagueof/blackout/master/Open%20Font%20License.markdown"},
        {"league-Blackout-Two-AM.ttf", "https://raw.githubusercontent.com/theleagueof/blackout/master/Blackout%20Two%20AM.ttf",
         "league-Blackout-OFL.txt", "https://raw.githubusercontent.com/theleagueof/blackout/master/Open%20Font%20License.markdown"},
        {"indestructible-Jost-Book.ttf", "https://raw.githubusercontent.com/indestructible-type/Jost/master/fonts/ttf/Jost-400-Book.ttf",
         "indestructible-Jost-OFL.txt", "https://raw.githubusercontent.com/indestructible-type/Jost/master/OFL.txt"},
        {"indestructible-Jost-Bold.ttf", "https://raw.githubusercontent.com/indestructible-type/Jost/master/fonts/ttf/Jost-700-Bold.ttf",
         "indestructible-Jost-OFL.txt", "https://raw.githubusercontent.com/indestructible-type/Jost/master/OFL.txt"},
    };
    QVector<QUrl> foundryUrls;
    QStringList foundryNames;
    QStringList foundryTargets;
    for (const auto &entry : foundryFonts) {
        const bool league = QString::fromLatin1(entry.file).startsWith(QStringLiteral("league-"));
        if (!uses(league ? "league" : "indestructible"))
            continue;
        const QDir dir =
            providerDir(league ? QStringLiteral("league") : QStringLiteral("indestructible"));
        QString fetchError;
        const QString licensePath = dir.filePath(QString::fromLatin1(entry.licenseFile));
        if (!QFile::exists(licensePath)) {
            const QByteArray license = fetch(QUrl(QString::fromLatin1(entry.licenseUrl)), &fetchError);
            if (!license.toUpper().contains("SIL OPEN FONT LICENSE")
                || !saveFile(licensePath, license)) {
                if (error && error->isEmpty())
                    *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                                 .arg(QString::fromLatin1(entry.licenseFile), fetchError);
                continue;
            }
        }
        const QString target = dir.filePath(QString::fromLatin1(entry.file));
        if (QFileInfo(target).size() >= kMinimumFontBytes) {
            ++available;
            continue;
        }
        foundryUrls << QUrl(QString::fromLatin1(entry.url));
        foundryNames << QString::fromLatin1(entry.file);
        foundryTargets << target;
    }
    const QVector<FetchItem> foundryResults = fetchBatch(foundryUrls, workers);
    for (int i = 0; i < foundryResults.size(); ++i) {
        if (!looksLikeFont(foundryResults.at(i).data)) {
            if (error && error->isEmpty())
                *error = QCoreApplication::translate("OnlineFonts", "No se pudo descargar %1: %2")
                             .arg(foundryNames.at(i), foundryResults.at(i).error);
            continue;
        }
        if (!saveFile(foundryTargets.at(i), foundryResults.at(i).data))
            continue;
        ++available;
        ++fetched;
    }

    // Medida del proceso completo: sitios, descargas a la vez y RAM libre.
    if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
        qWarning("DESCARGAS sitios=%d hilos=%d ram=%dMB ms=%lld nuevas=%d disponibles=%d",
                 int(providers.size()), workers, freeMemoryMb(),
                 static_cast<long long>(clock.elapsed()), fetched, available);

    if (downloaded)
        *downloaded = fetched;
    return available;
}

} // namespace et
