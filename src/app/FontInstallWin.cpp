#include "FontInstallWin.h"

#include "OnlineFonts.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QFile>
#include <QFontDatabase>
#include <QSettings>
#include <QProcessEnvironment>
#ifdef Q_OS_WIN
#include <windows.h>
#endif
#include <QStandardPaths>


#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

static QString userFontsDirectory()
{
    const QString local = QProcessEnvironment::systemEnvironment().value(QStringLiteral("LOCALAPPDATA"));
    QString base = local;
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/AppData/Local");
    const QString dir = QDir::toNativeSeparators(QDir(base).filePath(QStringLiteral("Microsoft/Windows/Fonts")));
    QDir().mkpath(dir);
    return dir;
}

namespace et {

static QString normalizedFontToken(QString value)
{
    value = value.toLower();
    QString out;
    out.reserve(value.size());
    for (const QChar c : value) {
        if (c.isLetterOrNumber())
            out.append(c);
    }
    return out;
}

static bool fontFileMatchesFamily(const QString &filePath, const QString &family)
{
    const QString needle = normalizedFontToken(family);
    if (needle.isEmpty())
        return false;
    const QString base = normalizedFontToken(QFileInfo(filePath).completeBaseName());
    if (base == needle || base.startsWith(needle) || needle.startsWith(base))
        return true;

    const int id = QFontDatabase::addApplicationFont(filePath);
    if (id < 0)
        return false;
    const QStringList families = QFontDatabase::applicationFontFamilies(id);
    QFontDatabase::removeApplicationFont(id);
    for (const QString &f : families) {
        const QString n = normalizedFontToken(f);
        if (n == needle || n.startsWith(needle) || needle.startsWith(n))
            return true;
    }
    return false;
}

static QString findFontFileInDir(const QString &dirPath, const QString &family)
{
    const QDir dir(dirPath);
    if (!dir.exists())
        return QString();
    const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.ttf"), QStringLiteral("*.otf"),
                                                  QStringLiteral("*.ttc")},
                                                  QDir::Files);
    const QString needle = normalizedFontToken(family);
    for (const QFileInfo &fi : files) {
        const QString base = normalizedFontToken(fi.completeBaseName());
        if (!base.isEmpty() && (base == needle || base.startsWith(needle) || needle.startsWith(base)))
            return fi.absoluteFilePath();
    }
    for (const QFileInfo &fi : files) {
        if (fontFileMatchesFamily(fi.absoluteFilePath(), family))
            return fi.absoluteFilePath();
    }
    return QString();
}

static QString resolveRegistryFontPath(const QString &value)
{
    if (value.isEmpty())
        return QString();
    QFileInfo fi(value);
    if (fi.isAbsolute() && fi.exists())
        return fi.absoluteFilePath();
    const QString userFontsDir = userFontsDirectory();
    if (!userFontsDir.isEmpty()) {
        const QString p = QDir(userFontsDir).filePath(value);
        if (QFile::exists(p))
            return p;
    }
    const QString sys = QDir(QStringLiteral("C:/Windows/Fonts")).filePath(value);
    if (QFile::exists(sys))
        return sys;
    return QString();
}

static QString findFontInRegistry(const QString &family, const QString &hive)
{
    QSettings reg(hive, QSettings::NativeFormat);
    const QStringList keys = reg.allKeys();
    const QString needle = family.trimmed();
    for (const QString &key : keys) {
        const QString name = key.trimmed();
        if (name.compare(needle, Qt::CaseInsensitive) == 0
            || name.startsWith(needle + QStringLiteral(" ("), Qt::CaseInsensitive)
            || name.startsWith(needle + QStringLiteral("&"), Qt::CaseInsensitive)) {
            return resolveRegistryFontPath(reg.value(key).toString().trimmed());
        }
    }
    return QString();
}

/// Busca el archivo de fuente (.ttf/.otf) de una familia en las carpetas
/// conocidas: registro, fuentes en línea descargadas, catálogo incluido y sistema.
QString findFontFilePath(const QString &family)
{
    const QString fam = family.trimmed();
    if (fam.isEmpty())
        return QString();

    const QString regUser = findFontInRegistry(
        fam, QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"));
    if (!regUser.isEmpty())
        return regUser;
    const QString regSys = findFontInRegistry(
        fam, QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"));
    if (!regSys.isEmpty())
        return regSys;

    QStringList onlineRoots;
    const auto pushRoot = [&onlineRoots](const QString &p) {
        if (p.isEmpty()) return;
        if (!QDir(p).exists()) return;
        if (!onlineRoots.contains(p, Qt::CaseInsensitive))
            onlineRoots.append(p);
    };
    pushRoot(et::onlineFontsDirectory());
    const QString roaming = QProcessEnvironment::systemEnvironment().value(QStringLiteral("APPDATA"));
    if (!roaming.isEmpty()) {
        pushRoot(QDir(roaming).filePath(QStringLiteral("Koma/Koma/online-fonts")));
        pushRoot(QDir(roaming).filePath(QStringLiteral("EditorTrad/EditorTrad/online-fonts")));
    }
    const QString needle = normalizedFontToken(fam);
    for (const QString &onlineRoot : onlineRoots) {
        QDir root(onlineRoot);
        if (!root.exists())
            continue;
        QStringList dirs;
        dirs << onlineRoot;
        const QFileInfoList providerDirs = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QFileInfo &pd : providerDirs)
            dirs << pd.absoluteFilePath();
        for (const QString &dir : dirs) {
            const QString found = findFontFileInDir(dir, fam);
            if (!found.isEmpty())
                return found;
        }
        // Respaldo recursivo por si la estructura tiene más niveles (solo por nombre,
        // para no bloquear la interfaz releyendo cientos de fuentes).
        QDirIterator it(onlineRoot, {QStringLiteral("*.ttf"), QStringLiteral("*.otf"),
                                     QStringLiteral("*.ttc")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            const QString base = normalizedFontToken(QFileInfo(path).completeBaseName());
            if (!base.isEmpty() && (base == needle || base.startsWith(needle) || needle.startsWith(base)))
                return path;
        }
    }

    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList searchDirs;
    const auto addBundled = [&](const QString &base) {
        const QString clean = QDir::cleanPath(base);
        if (clean.isEmpty()) return;
        for (const QString &rel : {QStringLiteral("fonts"), QStringLiteral("assets/fonts"), QStringLiteral("licenses/fonts")}) {
            const QString p = QDir(clean).filePath(rel);
            if (!searchDirs.contains(p, Qt::CaseInsensitive))
                searchDirs.append(p);
        }
    };
    addBundled(appDir);
    addBundled(QDir(appDir).filePath(QStringLiteral("..")));
    addBundled(QDir(appDir).filePath(QStringLiteral("../..")));
    addBundled(QDir::currentPath());
    addBundled(QDir::current().filePath(QStringLiteral("Build XP")));
    if (!searchDirs.contains(QStringLiteral("licenses/fonts"), Qt::CaseInsensitive))
        searchDirs.append(QStringLiteral("licenses/fonts"));
    for (const QString &dir : searchDirs) {
        const QString found = findFontFileInDir(dir, fam);
        if (!found.isEmpty())
            return found;
    }

    const QStringList systemDirs = {
        userFontsDirectory(),
        QStringLiteral("C:/Windows/Fonts"),
    };
    for (const QString &dir : systemDirs) {
        const QString found = findFontFileInDir(dir, fam);
        if (!found.isEmpty())
            return found;
    }
    return QString();
}

static bool isFontInstalledInHive(const QString &family, const QString &hive)
{
    const QString fam = family.trimmed();
    if (fam.isEmpty())
        return false;
    QSettings reg(hive, QSettings::NativeFormat);
    for (const QString &key : reg.allKeys()) {
        const QString name = key.trimmed();
        if (name.compare(fam, Qt::CaseInsensitive) == 0
            || name.startsWith(fam + QStringLiteral(" ("), Qt::CaseInsensitive)
            || name.startsWith(fam + QStringLiteral("&"), Qt::CaseInsensitive))
            return true;
    }
    return false;
}

/// Comprueba si una familia está registrada (usuario o sistema) en Windows.
bool isFontInstalled(const QString &family)
{
    return isFontInstalledInHive(family, QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"))
        || isFontInstalledInHive(family, QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"));
}

bool isFontInstalledForUser(const QString &family)
{
    return isFontInstalledInHive(family, QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"));
}

#ifdef Q_OS_WIN
static void broadcastFontChange()
{
    DWORD_PTR result = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_FONTCHANGE, 0, 0, SMTO_ABORTIFHUNG, 2000, &result);
}
#endif

/// Instala una fuente a nivel de usuario en Windows.
bool installFontToSystem(const QString &family, const QString &filePath)
{
    QString fam = family.trimmed();
    if (fam.isEmpty())
        fam = QFileInfo(filePath).completeBaseName().trimmed();
    if (fam.isEmpty())
        return false;
    if (filePath.isEmpty() || !QFile::exists(filePath))
        return false;
    const QString userFontsDir = userFontsDirectory();
    if (userFontsDir.isEmpty())
        return false;
    QDir().mkpath(userFontsDir);
    // Desinstalar entrada previa de la misma familia para no acumular archivos.
    if (isFontInstalledForUser(fam))
        uninstallFontFromSystem(fam);

    QString fileName = QFileInfo(filePath).fileName();
    QString destPath = QDir(userFontsDir).filePath(fileName);
    if (QFileInfo(destPath).absoluteFilePath() != QFileInfo(filePath).absoluteFilePath()) {
        QDir().mkpath(QFileInfo(destPath).absolutePath());
        if (QFile::exists(destPath)) {
            for (int i = 0; i < 20 && QFile::exists(destPath); ++i) {
                QFile::remove(destPath);
#ifdef Q_OS_WIN
                if (QFile::exists(destPath)) Sleep(100);
#endif
            }
        }
        // Si el archivo sigue bloqueado (fuente aún en uso por el proceso),
        // usar un nombre único para no fallar la instalación.
        if (QFile::exists(destPath)) {
            const QString base = QFileInfo(fileName).completeBaseName();
            const QString ext = QFileInfo(fileName).suffix();
            int counter = 1;
            do {
                fileName = base + QStringLiteral("_") + QString::number(counter) + QStringLiteral(".") + ext;
                destPath = QDir(userFontsDir).filePath(fileName);
                ++counter;
            } while (QFile::exists(destPath) && counter < 1000);
        }
        if (QFile::exists(destPath)) {
            // Último intento de borrado
            for (int i = 0; i < 10 && QFile::exists(destPath); ++i) {
                QFile::remove(destPath);
#ifdef Q_OS_WIN
                if (QFile::exists(destPath)) Sleep(200);
#endif
            }
        }
        if (QFile::exists(destPath))
            return false;
        if (!QFile::copy(filePath, destPath))
            return false;
    }

    const QString ext = QFileInfo(destPath).suffix().toLower();
    const QString type = (ext == QStringLiteral("otf")) ? QStringLiteral(" (OpenType)") : QStringLiteral(" (TrueType)");
    const QString regKey = fam + type;
    QSettings reg(QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"),
                  QSettings::NativeFormat);
    reg.setValue(regKey, QDir::toNativeSeparators(QFileInfo(destPath).absoluteFilePath()));
    reg.sync();

#ifdef Q_OS_WIN
    AddFontResourceExW(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(destPath).utf16()), FR_PRIVATE, nullptr);
    broadcastFontChange();
#endif
    return true;
}

/// Desinstala una fuente de usuario en Windows.
bool uninstallFontFromSystem(const QString &family)
{
    const QString fam = family.trimmed();
    if (fam.isEmpty())
        return false;
    QSettings reg(QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"),
                  QSettings::NativeFormat);
    const QStringList keys = reg.allKeys();
    QString fileName;
    QString matchedKey;
    for (const QString &key : keys) {
        const QString name = key.trimmed();
        if (name.compare(fam, Qt::CaseInsensitive) == 0
            || name.startsWith(fam + QStringLiteral(" ("), Qt::CaseInsensitive)
            || name.startsWith(fam + QStringLiteral("&"), Qt::CaseInsensitive)) {
            matchedKey = key;
            fileName = reg.value(key).toString().trimmed();
            break;
        }
    }
    if (matchedKey.isEmpty())
        return false;

    const QString resolved = resolveRegistryFontPath(fileName);
#ifdef Q_OS_WIN
    if (!resolved.isEmpty())
        RemoveFontResourceExW(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(resolved).utf16()), FR_PRIVATE, nullptr);
#endif

    reg.remove(matchedKey);
    reg.sync();

    if (!resolved.isEmpty()) {
        const QString userFontsDir = userFontsDirectory();
        const QString resolvedNorm = QDir::toNativeSeparators(QFileInfo(resolved).absoluteFilePath()).toLower();
        const QString userNorm = QDir::toNativeSeparators(QFileInfo(userFontsDir).absoluteFilePath()).toLower();
        if (!userNorm.isEmpty() && resolvedNorm.startsWith(userNorm)) {
            // El recurso de fuente puede tardar en liberarse: reintentar.
            for (int i = 0; i < 10; ++i) {
                if (QFile::remove(resolved))
                    break;
#ifdef Q_OS_WIN
                Sleep(100);
#endif
            }
        }
    }

#ifdef Q_OS_WIN
    broadcastFontChange();
#endif
    return true;
}

} // namespace et
