#include "SettingsDialog.h"

#include "OnlineFonts.h"
#include "core/SecureStore.h"
#include "core/PluginInterfaces.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace {

QLabel *note(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setStyleSheet(QStringLiteral("color: #5b6475;"));
    return label;
}

/// Un panel con desplazamiento: en pantallas bajas la lista de sitios de
/// fuentes no cabe entera y antes estiraba el diálogo fuera de la pantalla.
QScrollArea *scrollable(QWidget *page, QWidget *parent)
{
    auto *area = new QScrollArea(parent);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setWidget(page);
    return area;
}

} // namespace

SettingsDialog::SettingsDialog(QWidget *parent,
                               const QVector<et::ITranslationProvider *> &providers,
                               const QString &currentProvider,
                               const ProviderSetup &setup)
    : QDialog(parent)
{
    setWindowTitle(tr("Ajustes"));
    setModal(true);

    QSettings settings;
    m_endpoint = new QLineEdit(settings.value(QStringLiteral("translation/endpoint"),
                                              QStringLiteral("http://localhost:5000")).toString(), this);
    m_endpoint->setPlaceholderText(QStringLiteral("https://mi-servidor-libretranslate"));

    m_apiKey = new QLineEdit(et::secure::loadSecret(QStringLiteral("translation/apiKey")), this);
    m_apiKey->setEchoMode(QLineEdit::Password);
    m_apiKey->setPlaceholderText(tr("Opcional, si el servidor lo exige"));

    m_language = new QComboBox(this);
    m_language->addItem(tr("English"), QStringLiteral("en"));
    m_language->addItem(tr("Español"), QStringLiteral("es"));
    const QString savedLang = settings.value(QStringLiteral("ui/language"), QStringLiteral("en")).toString();
    m_language->setCurrentIndex(m_language->findData(savedLang) >= 0
                                    ? m_language->findData(savedLang) : 0);

    // --- Pestaña General: idioma y servidor de traducción.
    auto *languageForm = new QFormLayout;
    languageForm->addRow(tr("Language / Idioma:"), m_language);
    auto *languageBox = new QGroupBox(tr("Language / Idioma"), this);
    languageBox->setLayout(languageForm);
    languageBox->layout()->addWidget(
        note(tr("Idioma de la interfaz (English por defecto). Se aplica en el siguiente arranque."), this));

    // --- Proveedores: OCR, exportación e idiomas. El motor de traducción se
    // elige en la ventana principal; aquí solo se configura su servidor.
    auto fillOptions = [](QComboBox *combo, const QVector<ProviderOption> &options) {
        for (const ProviderOption &option : options)
            combo->addItem(option.name, option.id);
    };
    auto selectOption = [](QComboBox *combo, const QString &id) {
        const int index = combo->findData(id);
        if (index >= 0)
            combo->setCurrentIndex(index);
    };

    m_ocrProvider = new QComboBox(this);
    m_exporter = new QComboBox(this);
    m_ocrLanguage = new QComboBox(this);
    m_ocrAlternatives = new QComboBox(this);
    m_sourceLanguage = new QComboBox(this);
    m_targetLanguage = new QComboBox(this);
    // Nombres para la prueba automática del ciclo de Ajustes.
    m_ocrProvider->setObjectName(QStringLiteral("settingsOcr"));
    m_exporter->setObjectName(QStringLiteral("settingsExporter"));
    m_ocrLanguage->setObjectName(QStringLiteral("settingsOcrLanguage"));
    m_ocrAlternatives->setObjectName(QStringLiteral("settingsOcrAlternatives"));
    m_sourceLanguage->setObjectName(QStringLiteral("settingsSource"));
    m_targetLanguage->setObjectName(QStringLiteral("settingsTarget"));
    fillOptions(m_ocrProvider, setup.ocrProviders);
    fillOptions(m_exporter, setup.exporters);
    fillOptions(m_ocrLanguage, setup.ocrLanguages);
    fillOptions(m_sourceLanguage, setup.sourceLanguages);
    fillOptions(m_targetLanguage, setup.targetLanguages);
    selectOption(m_ocrProvider, setup.ocrId);
    selectOption(m_exporter, setup.exporterId);
    selectOption(m_ocrLanguage, setup.ocrLanguage);
    // Opciones por línea: 1 es la lectura de siempre (la más rápida); 2 y 3
    // añaden lecturas alternativas de cada línea para elegir en la transcripción.
    m_ocrAlternatives->addItem(tr("1 (solo la mejor)"), QStringLiteral("1"));
    m_ocrAlternatives->addItem(tr("2"), QStringLiteral("2"));
    m_ocrAlternatives->addItem(tr("3"), QStringLiteral("3"));
    {
        const int saved = qBound(1, settings.value(QStringLiteral("ocr/alternatives"), 1).toInt(), 3);
        const int initial = setup.ocrAlternatives >= 1 && setup.ocrAlternatives <= 3
                                ? setup.ocrAlternatives : saved;
        selectOption(m_ocrAlternatives, QString::number(initial));
    }
    selectOption(m_sourceLanguage, setup.sourceLanguage);
    selectOption(m_targetLanguage, setup.targetLanguage);

    m_translationProvider = new QComboBox(this);
    m_translationProvider->setObjectName(QStringLiteral("settingsTranslation"));
    for (auto *provider : providers) {
        m_translationProvider->addItem(provider->displayName(), provider->id());
        m_translationProvider->setItemData(m_translationProvider->count() - 1,
            provider->defaultConfig().contains(QStringLiteral("endpoint")), Qt::UserRole + 1);
    }
    const QString selected = currentProvider.isEmpty()
        ? settings.value(QStringLiteral("translation/provider")).toString() : currentProvider;
    const int selectedIndex = m_translationProvider->findData(selected);
    if (selectedIndex >= 0)
        m_translationProvider->setCurrentIndex(selectedIndex);

    auto *translationForm = new QFormLayout;
    translationForm->addRow(tr("Motor de traducción:"), m_translationProvider);
    translationForm->addRow(tr("Servidor:"), m_endpoint);
    translationForm->addRow(tr("Clave de API:"), m_apiKey);
    const auto updateServerFields = [this, translationForm] {
        const bool usesServer = m_translationProvider->currentData(Qt::UserRole + 1).toBool();
        m_endpoint->setVisible(usesServer);
        m_apiKey->setVisible(usesServer);
        translationForm->labelForField(m_endpoint)->setVisible(usesServer);
        translationForm->labelForField(m_apiKey)->setVisible(usesServer);
    };
    connect(m_translationProvider, &QComboBox::currentIndexChanged, this,
            updateServerFields);
    updateServerFields();
    auto *translationBox = new QGroupBox(tr("Traducción"), this);
    translationBox->setLayout(translationForm);
    translationBox->layout()->addWidget(
        note(tr("El texto reconocido se envía al servidor de traducción; la imagen nunca se envía."), this));

    auto *providersBox = new QGroupBox(tr("Proveedores"), this);
    auto *providersForm = new QFormLayout(providersBox);
    providersForm->addRow(tr("OCR:"), m_ocrProvider);
    providersForm->addRow(tr("Exportación:"), m_exporter);
    providersForm->addRow(tr("Idioma del OCR:"), m_ocrLanguage);
    providersForm->addRow(tr("Opciones por línea:"), m_ocrAlternatives);
    providersForm->addRow(tr("Origen:"), m_sourceLanguage);
    providersForm->addRow(tr("Destino:"), m_targetLanguage);
    providersBox->layout()->addWidget(
        note(tr("Se aplican al pulsar Aplicar o Aceptar. El motor de traducción se elige "
                "en la barra de la ventana principal."), this));
    providersBox->layout()->addWidget(
        note(tr("Opciones por línea: 1 es la lectura de siempre, la más rápida. "
                "2 o 3 añaden lecturas alternativas de cada línea para elegir en la transcripción "
                "y cuestan más tiempo de proceso."), this));

    auto *generalPage = new QWidget(this);
    auto *generalLayout = new QVBoxLayout(generalPage);
    generalLayout->addWidget(languageBox);
    generalLayout->addWidget(providersBox);
    generalLayout->addWidget(translationBox);
    generalLayout->addStretch(1);

    // --- Pestaña Tipografías: carpeta propia y sitios que se consultan.
    m_fontFolder = new QLineEdit(settings.value(QStringLiteral("fonts/libraryDirs")).toString(), this);
    m_fontFolder->setPlaceholderText(tr("Sin carpeta: solo catálogo y fuentes instaladas"));
    auto *browse = new QPushButton(tr("Elegir carpeta…"), this);
    auto *clear = new QPushButton(tr("Quitar"), this);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString start = m_fontFolder->text().split(QLatin1Char(';')).value(0).trimmed();
        const QString folder = QFileDialog::getExistingDirectory(
            this, tr("Carpeta de tipografías propias"), start, QFileDialog::ShowDirsOnly);
        if (!folder.isEmpty())
            m_fontFolder->setText(QDir::toNativeSeparators(folder));
    });
    connect(clear, &QPushButton::clicked, m_fontFolder, &QLineEdit::clear);

    // Los botones van debajo: así la ruta ocupa todo el ancho y se lee entera.
    auto *folderButtons = new QHBoxLayout;
    folderButtons->addStretch(1);
    folderButtons->addWidget(browse);
    folderButtons->addWidget(clear);

    auto *folderBox = new QGroupBox(tr("Tipografías propias"), this);
    auto *folderLayout = new QVBoxLayout(folderBox);
    auto *folderForm = new QFormLayout;
    folderForm->addRow(tr("Mi carpeta:"), m_fontFolder);
    folderForm->addRow(folderButtons);
    folderLayout->addLayout(folderForm);
    folderLayout->addWidget(
        note(tr("La carpeta solo se lee, se busca en sus subcarpetas y se olvida al cerrar el programa: "
                "no se copia ni se incluye en el programa. Usa solo tipografías con licencia para este uso. "
                "Vacía el campo para desactivarla."),
             this));

    const QStringList active = et::enabledFontProviders();
    auto *sourcesBox = new QGroupBox(tr("Sitios de tipografías en línea"), this);
    auto *sourcesGrid = new QGridLayout(sourcesBox);
    int row = 0;
    for (const et::FontProvider &provider : et::fontProviders()) {
        auto *check = new QCheckBox(provider.name, sourcesBox);
        check->setChecked(active.contains(provider.id));
        check->setProperty("providerId", provider.id);
        m_providerChecks.append(check);
        sourcesGrid->addWidget(check, row, 0);
        sourcesGrid->addWidget(note(provider.license, sourcesBox), row, 1);
        ++row;
    }
    sourcesGrid->setColumnStretch(1, 1);
    sourcesGrid->setVerticalSpacing(6);
    sourcesGrid->setRowMinimumHeight(row, 8);
    sourcesBox->layout()->addWidget(
        note(tr("Solo se consultan los sitios marcados. Desmarcar uno acelera la búsqueda y evita "
                "licencias que no quieras. Si no hay ninguno marcado, la búsqueda en línea no se hace."),
             this));

    auto *resultsBox = new QGroupBox(tr("Resultados del comparador"), this);
    auto *resultsForm = new QFormLayout(resultsBox);
    m_fontResultLimit = new QSpinBox(this);
    m_fontResultLimit->setObjectName(QStringLiteral("settingsFontResultLimit"));
    m_fontResultLimit->setRange(et::kDefaultFontResultLimit, et::kMaxFontResultLimit);
    m_fontResultLimit->setValue(et::fontResultLimit());
    resultsForm->addRow(tr("Cantidad de resultados:"), m_fontResultLimit);
    resultsBox->layout()->addWidget(
        note(tr("Se muestran solo los mejores resultados del comparador. De fábrica son 5; "
                "súbelo hasta 20 si quieres ver más alternativas."),
             this));

    auto *fontsPage = new QWidget(this);
    auto *fontsLayout = new QVBoxLayout(fontsPage);
    fontsLayout->addWidget(folderBox);
    fontsLayout->addWidget(resultsBox);
    fontsLayout->addWidget(sourcesBox);
    fontsLayout->addStretch(1);

    auto *tabs = new QTabWidget(this);
    tabs->addTab(scrollable(generalPage, this), tr("General"));
    tabs->addTab(scrollable(fontsPage, this), tr("Tipografías"));

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Aceptar"));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancelar"));
    // «Aplicar» guarda y usa los valores sin cerrar el diálogo; el usuario no
    // tiene que aceptar, cerrar la app y volver a abrirla para ver el cambio.
    auto *apply = buttons->addButton(tr("Aplicar"), QDialogButtonBox::ApplyRole);
    apply->setObjectName(QStringLiteral("settingsApply"));
    connect(apply, &QPushButton::clicked, this, [this] {
        emit applyRequested();
        if (m_applyNote) {
            m_applyNote->setText(tr("Cambios aplicados."));
            QTimer::singleShot(2500, m_applyNote, &QLabel::clear);
        }
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    m_applyNote = new QLabel(this);
    m_applyNote->setStyleSheet(QStringLiteral("color: #2e7d32;"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->addWidget(tabs, 1);
    layout->addWidget(m_applyNote);
    layout->addWidget(buttons);
    setMinimumSize(560, 420);
    resize(680, 560);
    // La ruta larga se lee desde el principio; el cursor no la deja cortada.
    m_fontFolder->setCursorPosition(0);
}

QString SettingsDialog::translationProvider() const
{
    return m_translationProvider->currentData().toString();
}

QString SettingsDialog::ocrProvider() const
{
    return m_ocrProvider ? m_ocrProvider->currentData().toString() : QString();
}

QString SettingsDialog::exportProvider() const
{
    return m_exporter ? m_exporter->currentData().toString() : QString();
}

QString SettingsDialog::ocrLanguage() const
{
    return m_ocrLanguage ? m_ocrLanguage->currentData().toString() : QString();
}

int SettingsDialog::ocrAlternatives() const
{
    return m_ocrAlternatives ? qBound(1, m_ocrAlternatives->currentData().toInt(), 3) : 1;
}

QString SettingsDialog::sourceLanguage() const
{
    return m_sourceLanguage ? m_sourceLanguage->currentData().toString() : QString();
}

QString SettingsDialog::targetLanguage() const
{
    return m_targetLanguage ? m_targetLanguage->currentData().toString() : QString();
}

QString SettingsDialog::endpoint() const
{
    return m_endpoint->text().trimmed();
}

QString SettingsDialog::apiKey() const
{
    return m_apiKey->text();
}

QString SettingsDialog::uiLanguage() const
{
    return m_language ? m_language->currentData().toString() : QStringLiteral("en");
}

QStringList SettingsDialog::fontDirectories() const
{
    QStringList directories;
    for (const QString &part : m_fontFolder->text().split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty())
            directories << trimmed;
    }
    return directories;
}

QStringList SettingsDialog::fontProviders() const
{
    QStringList ids;
    for (QCheckBox *check : m_providerChecks) {
        if (check->isChecked())
            ids << check->property("providerId").toString();
    }
    return ids;
}

int SettingsDialog::fontResultLimit() const
{
    return m_fontResultLimit ? m_fontResultLimit->value() : et::kDefaultFontResultLimit;
}
