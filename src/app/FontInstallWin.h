#pragma once

#include <QString>

namespace et {

/// Busca el archivo de fuente (.ttf/.otf) de una familia.
QString findFontFilePath(const QString &family);

/// Comprueba si una familia está registrada (usuario o sistema).
bool isFontInstalled(const QString &family);

/// Comprueba si está registrada por el usuario (HKCU).
bool isFontInstalledForUser(const QString &family);

/// Instala una fuente a nivel de usuario en Windows.
bool installFontToSystem(const QString &family, const QString &filePath);

/// Desinstala una fuente de usuario en Windows.
bool uninstallFontFromSystem(const QString &family);

} // namespace et
