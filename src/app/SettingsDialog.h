#pragma once

#include <QDialog>
#include <QStringList>
#include <QVector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;
namespace et { class ITranslationProvider; }

/// Una opción de un desplegable: identificador estable y nombre visible.
struct ProviderOption
{
    QString id;
    QString name;
};

/// Opciones y selección actual de los proveedores que se eligen en Ajustes.
/// La ventana principal las rellena desde sus propios desplegables; el motor
/// de traducción se queda en la ventana, no aquí.
struct ProviderSetup
{
    QVector<ProviderOption> ocrProviders;
    QVector<ProviderOption> exporters;
    QVector<ProviderOption> ocrLanguages;
    QVector<ProviderOption> sourceLanguages;
    QVector<ProviderOption> targetLanguages;
    QString ocrId;
    QString exporterId;
    QString ocrLanguage;
    /// Lecturas por línea del OCR: 1 (solo la mejor), 2 o 3.
    int ocrAlternatives = 1;
    QString sourceLanguage;
    QString targetLanguage;
};

/// Ajustes de la interfaz, de la traducción y de las tipografías. La clave de
/// API se guarda cifrada con el almacén del sistema (DPAPI en Windows), nunca
/// en el proyecto ni en la imagen. La carpeta de tipografías es del usuario: la
/// app solo la lee, no la copia ni la distribuye. La pestaña de tipografías
/// también elige qué sitios de fuentes se consultan.
class SettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SettingsDialog(QWidget *parent = nullptr,
                            const QVector<et::ITranslationProvider *> &providers = {},
                            const QString &currentProvider = QString(),
                            const ProviderSetup &setup = {});
    QString translationProvider() const;
    QString ocrProvider() const;
    QString exportProvider() const;
    QString ocrLanguage() const;
    int ocrAlternatives() const;
    bool ocrEnhanceImage() const;
    QString sourceLanguage() const;
    QString targetLanguage() const;

    /// Umbral de confianza del OCR: bloques por debajo se ocultan en la lista (0-100).
    int ocrConfidenceThreshold() const;

    QString endpoint() const;
    QString apiKey() const;
    /// Carpetas indicadas por el usuario; vacío significa «desactivado».
    QStringList fontDirectories() const;
    /// Claves de los sitios de fuentes activos; vacío significa «ninguno».
    QStringList fontProviders() const;
    /// Cuántos resultados del comparador se muestran (5 de fábrica, hasta 20).
    int fontResultLimit() const;
    bool onlineOnlyFonts() const;
    /// Idioma de la interfaz: "en" (predeterminado) o "es".
    QString uiLanguage() const;
    /// Estilo de la interfaz: "light" (predeterminado) o "dark".
    QString uiStyle() const;
    /// Tamaño de letra de la interfaz en puntos (8-24, 10 de fábrica).
    int uiFontSize() const;

signals:
    /// El usuario pulsó «Aplicar»: los valores actuales se guardan y se usan
    /// ya, sin cerrar el diálogo ni reiniciar la aplicación.
    void applyRequested();

private:
    QLabel *m_applyNote = nullptr;
    QLineEdit *m_endpoint = nullptr;
    QLineEdit *m_apiKey = nullptr;
    QLineEdit *m_fontFolder = nullptr;
    QSpinBox *m_fontResultLimit = nullptr;
    QComboBox *m_language = nullptr;
    QComboBox *m_style = nullptr;
    QSpinBox *m_uiFontSize = nullptr;
    QComboBox *m_translationProvider = nullptr;
    QComboBox *m_ocrProvider = nullptr;
    QComboBox *m_exporter = nullptr;
    QComboBox *m_ocrLanguage = nullptr;
    QComboBox *m_ocrAlternatives = nullptr;
    QCheckBox *m_enhanceOcrCheck = nullptr;
    QComboBox *m_sourceLanguage = nullptr;
    QComboBox *m_targetLanguage = nullptr;
    QSpinBox *m_confidenceThreshold = nullptr;
    QVector<QCheckBox *> m_providerChecks;
    QCheckBox *m_onlineOnlyCheck = nullptr;
};
