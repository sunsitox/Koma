#include "SettingsDialog.h"
#include "MainWindow.h"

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
    label->setObjectName(QStringLiteral("hintLabel"));
    return label;
}

/// Un panel con desplazamiento: en pantallas bajas la lista de sitios de
/// fuentes no cabe entera y antes estiraba el diálogo fuera de la pantalla.
QScrollArea *scrollable(QWidget *page, QWidget *parent)
{
    page->setObjectName(QStringLiteral("scrollPage"));
    page->setAttribute(Qt::WA_StyledBackground, true);
    auto *area = new QScrollArea(parent);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setAttribute(Qt::WA_StyledBackground, true);
    area->viewport()->setAttribute(Qt::WA_StyledBackground, true);
    area->setWidget(page);
    return area;
}

/// Código base de un idioma: «es-ES» y «es_MX» cuentan como «es».
QString baseLanguage(const QString &code)
{
    QString lower = code.trimmed().toLower();
    const int dash = lower.indexOf(QLatin1Char('-'));
    if (dash >= 0)
        lower = lower.left(dash);
    const int underscore = lower.indexOf(QLatin1Char('_'));
    if (underscore >= 0)
        lower = lower.left(underscore);
    return lower;
}

int findLanguageIndex(const QComboBox *combo, const QString &wanted)
{
    int index = combo->findData(wanted);
    if (index >= 0 || wanted.isEmpty())
        return index;
    const QString base = baseLanguage(wanted);
    for (int i = 0; i < combo->count(); ++i) {
        if (baseLanguage(combo->itemData(i).toString()) == base)
            return i;
    }
    return -1;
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

    m_style = new QComboBox(this);
    m_style->addItem(tr("Claro"), QStringLiteral("light"));
    m_style->addItem(tr("Oscuro"), QStringLiteral("dark"));
    const QString savedStyle = settings.value(QStringLiteral("ui/style"), QStringLiteral("light")).toString();
    m_style->setCurrentIndex(m_style->findData(savedStyle) >= 0
                                 ? m_style->findData(savedStyle) : 0);

    m_uiFontSize = new QSpinBox(this);
    m_uiFontSize->setObjectName(QStringLiteral("settingsUiFontSize"));
    m_uiFontSize->setRange(8, 24);
    m_uiFontSize->setValue(qBound(8, settings.value(QStringLiteral("ui/fontSize"), 10).toInt(), 24));
    m_uiFontSize->setSuffix(tr(" pt"));
    m_uiFontSize->setMinimumWidth(90);
    m_uiFontSize->setToolTip(tr("Aumenta el texto de transcripción y traducción en el panel de detalles."));

    // --- Pestaña General: idioma y servidor de traducción.
    auto *languageForm = new QFormLayout;
    languageForm->addRow(tr("Language / Idioma:"), m_language);
    languageForm->addRow(tr("Estilo:"), m_style);
    languageForm->addRow(tr("Tamaño de letra:"), m_uiFontSize);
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
        m_translationProvider->setItemData(m_translationProvider->count() - 1,
            provider->defaultConfig().value(QStringLiteral("endpoint")).toString(), Qt::UserRole + 3);
    }
    const QString selected = currentProvider.isEmpty()
        ? settings.value(QStringLiteral("translation/provider")).toString() : currentProvider;
    const int selectedIndex = m_translationProvider->findData(selected);
    if (selectedIndex >= 0)
        m_translationProvider->setCurrentIndex(selectedIndex);
    if (!settings.contains(QStringLiteral("translation/endpoint"))) {
        for (auto *provider : providers) {
            if (provider->id() == selected) {
                const QString ep = provider->defaultConfig().value(QStringLiteral("endpoint")).toString();
                if (!ep.isEmpty())
                    m_endpoint->setText(ep);
                break;
            }
        }
    }

    auto *translationForm = new QFormLayout;
    translationForm->addRow(tr("Motor de traducción:"), m_translationProvider);
    translationForm->addRow(tr("Servidor:"), m_endpoint);
    translationForm->addRow(tr("Clave de API:"), m_apiKey);
    const auto updateServerFields = [this, translationForm] {
        const bool usesServer = m_translationProvider->currentData(Qt::UserRole + 1).toBool();
        const QString defaultEndpoint =
            m_translationProvider->currentData(Qt::UserRole + 3).toString();
        // Si el campo está vacío o coincide con el valor por defecto de otro
        // motor, se rellena con el del motor seleccionado.
        const QString current = m_endpoint->text().trimmed();
        bool replace = current.isEmpty();
        for (int i = 0; i < m_translationProvider->count(); ++i) {
            const QString other = m_translationProvider->itemData(i, Qt::UserRole + 3).toString();
            if (!other.isEmpty() && current == other) {
                replace = true;
                break;
            }
        }
        if (replace && !defaultEndpoint.isEmpty())
            m_endpoint->setText(defaultEndpoint);
        m_endpoint->setVisible(usesServer);
        m_apiKey->setVisible(usesServer);
        translationForm->labelForField(m_endpoint)->setVisible(usesServer);
        translationForm->labelForField(m_apiKey)->setVisible(usesServer);
    };
    connect(m_translationProvider, &QComboBox::currentIndexChanged, this,
            updateServerFields);
    updateServerFields();
    // El origen y el destino son los del motor elegido: al cambiarlo se
    // rehacen sus listas. Cada motor recuerda sus idiomas; si el idioma
    // anterior no existe en el motor nuevo (por ejemplo «es-MX» en Google),
    // se elige una variante del mismo idioma.
    QString activeProvider = m_translationProvider->currentData().toString();
    connect(m_translationProvider, &QComboBox::currentIndexChanged, this,
            [this, providers, activeProvider]() mutable {
        const QString newProvider = m_translationProvider->currentData().toString();
        const QString previousSource = m_sourceLanguage->currentData().toString();
        const QString previousTarget = m_targetLanguage->currentData().toString();
        if (activeProvider != newProvider && !previousSource.isEmpty())
            rememberProviderLanguages(activeProvider, previousSource, previousTarget);
        activeProvider = newProvider;
        QStringList languages;
        for (auto *provider : providers) {
            if (provider && provider->id() == m_translationProvider->currentData().toString()) {
                languages = provider->languages();
                break;
            }
        }
        if (languages.isEmpty())
            languages = {QStringLiteral("auto"), QStringLiteral("en"), QStringLiteral("es")};
        m_sourceLanguage->clear();
        m_targetLanguage->clear();
        bool hasAuto = false;
        for (const QString &code : languages) {
            if (code == QLatin1String("auto")) {
                m_sourceLanguage->addItem(languageDisplayName(code), code);
                hasAuto = true;
                continue;
            }
            m_sourceLanguage->addItem(languageDisplayName(code), code);
            m_targetLanguage->addItem(languageDisplayName(code), code);
        }
        if (!hasAuto)
            m_sourceLanguage->insertItem(0, languageDisplayName(QStringLiteral("auto")),
                                         QStringLiteral("auto"));
        const QString rememberedSource = rememberedProviderLanguage(newProvider, false);
        const QString rememberedTarget = rememberedProviderLanguage(newProvider, true);
        const QString wantedSource =
            rememberedSource.isEmpty() ? previousSource : rememberedSource;
        const QString wantedTarget =
            rememberedTarget.isEmpty() ? previousTarget : rememberedTarget;
        const int sourceIndex = findLanguageIndex(m_sourceLanguage, wantedSource);
        m_sourceLanguage->setCurrentIndex(sourceIndex >= 0 ? sourceIndex : 0);
        int targetIndex = findLanguageIndex(m_targetLanguage, wantedTarget);
        if (targetIndex < 0)
            targetIndex = findLanguageIndex(m_targetLanguage, QStringLiteral("es"));
        m_targetLanguage->setCurrentIndex(targetIndex >= 0 ? targetIndex : 0);
    });
    auto *translationBox = new QGroupBox(tr("Traducción"), this);
    translationBox->setLayout(translationForm);
    translationBox->layout()->addWidget(
        note(tr("El texto reconocido se envía al servidor configurado; la imagen nunca se envía."), this));

    auto *providersBox = new QGroupBox(tr("Proveedores"), this);
    auto *providersForm = new QFormLayout(providersBox);
    providersForm->addRow(tr("OCR:"), m_ocrProvider);
    providersForm->addRow(tr("Exportación:"), m_exporter);
    providersForm->addRow(tr("Idioma del OCR:"), m_ocrLanguage);
    providersForm->addRow(tr("Opciones por línea:"), m_ocrAlternatives);

    m_enhanceOcrCheck = new QCheckBox(tr("Mejorar imagen antes del OCR"), this);
    m_enhanceOcrCheck->setChecked(QSettings().value(QStringLiteral("ocr/enhanceImage"), true).toBool());
    m_enhanceOcrCheck->setToolTip(tr("Aplica auto-contraste, nitidez, corrección de gamma y ampliación en regiones pequeñas antes de enviar la imagen al motor OCR."));
    providersForm->addRow(tr("Mejora de imagen:"), m_enhanceOcrCheck);
    providersBox->layout()->addWidget(
        note(tr("Se aplican al pulsar Aplicar o Aceptar. El motor de traducción se elige "
                "en la barra de la ventana principal."), this));
    providersBox->layout()->addWidget(
        note(tr("Opciones por línea: 1 es la lectura de siempre, la más rápida. "
                "2 o 3 añaden lecturas alternativas de cada línea para elegir en la transcripción "
                "y cuestan más tiempo de proceso."), this));

    // --- Pestaña General: solo idioma de la interfaz.
    auto *generalPage = new QWidget(this);
    auto *generalLayout = new QVBoxLayout(generalPage);
    generalLayout->addWidget(languageBox);
    generalLayout->addStretch(1);

    // --- Pestaña OCR: motor, idioma, alternativas y umbral de confianza.
    m_confidenceThreshold = new QSpinBox(this);
    m_confidenceThreshold->setObjectName(QStringLiteral("settingsConfidence"));
    m_confidenceThreshold->setRange(0, 100);
    m_confidenceThreshold->setValue(settings.value(QStringLiteral("ocr/confidenceThreshold"), 0).toInt());
    m_confidenceThreshold->setSuffix(QStringLiteral(" %"));
    auto *confidenceBox = new QGroupBox(tr("Umbral de confianza"), this);
    auto *confidenceForm = new QFormLayout(confidenceBox);
    confidenceForm->addRow(tr("Ocultar bloques por debajo de:"), m_confidenceThreshold);
    confidenceBox->layout()->addWidget(
        note(tr("Los bloques con confianza menor se ocultan de la lista pero no se borran. 0 = mostrar todos."), this));

    // Proveedores OCR: se quita origen/destino (van a Traducción).
    auto *ocrPage = new QWidget(this);
    auto *ocrLayout = new QVBoxLayout(ocrPage);
    ocrLayout->addWidget(providersBox);
    ocrLayout->addWidget(confidenceBox);
    ocrLayout->addStretch(1);

    // --- Pestaña Traducción: motor, servidor, idiomas origen/destino.
    auto *translationPage = new QWidget(this);
    auto *translationLayout = new QVBoxLayout(translationPage);
    translationLayout->addWidget(translationBox);
    // Origen y destino en la pestaña de traducción.
    auto *languagesBox = new QGroupBox(tr("Idiomas"), this);
    auto *languagesForm = new QFormLayout(languagesBox);
    languagesForm->addRow(tr("Origen:"), m_sourceLanguage);
    languagesForm->addRow(tr("Destino:"), m_targetLanguage);
    translationLayout->addWidget(languagesBox);
    translationLayout->addStretch(1);

    // --- Pestaña Avanzado: reservada para depuración y rendimiento.
    auto *advancedPage = new QWidget(this);
    auto *advancedLayout = new QVBoxLayout(advancedPage);
    advancedLayout->addWidget(note(tr("Opciones avanzadas (depuración, rendimiento, exportación) se añadirán aquí."), this));
    advancedLayout->addStretch(1);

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
    auto *sourcesLayout = new QVBoxLayout(sourcesBox);
    auto *sourcesGrid = new QGridLayout;
    sourcesGrid->setHorizontalSpacing(12);
    sourcesGrid->setVerticalSpacing(8);
    sourcesGrid->setColumnStretch(1, 1);
    int row = 0;
    for (const et::FontProvider &provider : et::fontProviders()) {
        auto *check = new QCheckBox(provider.name, sourcesBox);
        check->setChecked(active.contains(provider.id));
        check->setProperty("providerId", provider.id);
        check->setToolTip(provider.license);
        check->setMinimumWidth(150);
        m_providerChecks.append(check);
        auto *licenseLabel = new QLabel(provider.license, sourcesBox);
        licenseLabel->setObjectName(QStringLiteral("hintLabel"));
        QFont lf = licenseLabel->font(); lf.setPointSize(9); licenseLabel->setFont(lf);
        licenseLabel->setWordWrap(true);
        sourcesGrid->addWidget(check, row, 0);
        sourcesGrid->addWidget(licenseLabel, row, 1);
        ++row;
    }
    sourcesGrid->setRowMinimumHeight(row, 8);
    sourcesLayout->addLayout(sourcesGrid);

    // Botones rápidos para marcar o desmarcar todos los sitios de un golpe.
    auto *toggleRow = new QHBoxLayout;
    auto *selectAll = new QPushButton(tr("Marcar todos"), sourcesBox);
    auto *selectNone = new QPushButton(tr("Desmarcar todos"), sourcesBox);
    auto *countLabel = new QLabel(sourcesBox);
    countLabel->setObjectName(QStringLiteral("hintLabel"));
    QFont cf = countLabel->font(); cf.setPointSize(9); countLabel->setFont(cf);
    const auto updateCount = [this, countLabel] {
        int n = 0;
        for (QCheckBox *check : m_providerChecks)
            if (check->isChecked())
                ++n;
        countLabel->setText(tr("%1 de %2 activos").arg(n).arg(m_providerChecks.size()));
    };
    for (QCheckBox *check : m_providerChecks)
        connect(check, &QCheckBox::toggled, this, [updateCount](bool) { updateCount(); });
    connect(selectAll, &QPushButton::clicked, this, [this, updateCount] {
        for (QCheckBox *check : m_providerChecks)
            check->setChecked(true);
        updateCount();
    });
    connect(selectNone, &QPushButton::clicked, this, [this, updateCount] {
        for (QCheckBox *check : m_providerChecks)
            check->setChecked(false);
        updateCount();
    });
    updateCount();
    toggleRow->addWidget(selectAll);
    toggleRow->addWidget(selectNone);
    toggleRow->addStretch(1);
    toggleRow->addWidget(countLabel);
    sourcesLayout->addLayout(toggleRow);
    sourcesLayout->addWidget(
        note(tr("Solo se consultan los sitios marcados. Desmarcar uno acelera la búsqueda y evita "
                "licencias que no quieras. Si no hay ninguno marcado, la búsqueda en línea no se hace."),
             this));

    m_onlineOnlyCheck = new QCheckBox(tr("Mostrar fuentes del dispositivo (instaladas en el sistema)"), sourcesBox);
    m_onlineOnlyCheck->setObjectName(QStringLiteral("settingsOnlineOnly"));
    m_onlineOnlyCheck->setChecked(!et::onlineOnlyFonts());
    m_onlineOnlyCheck->setToolTip(tr("Cuando está activo, el comparador usa también las fuentes instaladas "
                                    "en el sistema. Si se desactiva, solo se usan las fuentes en línea."));
    sourcesLayout->addWidget(m_onlineOnlyCheck);

    auto *resultsBox = new QGroupBox(tr("Resultados del comparador"), this);
    auto *resultsForm = new QFormLayout(resultsBox);
    m_fontResultLimit = new QSpinBox(this);
    m_fontResultLimit->setObjectName(QStringLiteral("settingsFontResultLimit"));
    m_fontResultLimit->setRange(et::kDefaultFontResultLimit, et::kMaxFontResultLimit);
    m_fontResultLimit->setValue(et::fontResultLimit());
    m_fontResultLimit->setSuffix(tr(" resultados"));
    m_fontResultLimit->setMinimumWidth(90);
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
    tabs->addTab(scrollable(ocrPage, this), tr("OCR"));
    tabs->addTab(scrollable(translationPage, this), tr("Traducción"));
    tabs->addTab(scrollable(fontsPage, this), tr("Tipografías"));
    tabs->addTab(scrollable(advancedPage, this), tr("Avanzado"));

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
    m_applyNote->setObjectName(QStringLiteral("hintLabel"));
    // El color del aviso de "Cambios aplicados" se adapta al tema actual.
    const QString initialStyle = QSettings().value(QStringLiteral("ui/style"),
                                                    QStringLiteral("light")).toString();
    m_applyNote->setStyleSheet(initialStyle == QStringLiteral("dark")
                                  ? QStringLiteral("color: #66bb6a;")
                                  : QStringLiteral("color: #2e7d32;"));

    // El diálogo usa el mismo estilo global que la ventana principal, para que
    // no se vea en blanco cuando la app está en modo oscuro.
    setStyleSheet(komaAppStyleSheet(initialStyle));
    connect(m_style, &QComboBox::currentIndexChanged, this, [this] {
        const QString style = m_style->currentData().toString();
        setStyleSheet(komaAppStyleSheet(style));
        if (m_applyNote)
            m_applyNote->setStyleSheet(style == QStringLiteral("dark")
                                          ? QStringLiteral("color: #66bb6a;")
                                          : QStringLiteral("color: #2e7d32;"));
    });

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

QString SettingsDialog::uiStyle() const
{
    return m_style ? m_style->currentData().toString() : QStringLiteral("light");
}

int SettingsDialog::uiFontSize() const
{
    return m_uiFontSize ? qBound(8, m_uiFontSize->value(), 24) : 10;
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

int SettingsDialog::ocrConfidenceThreshold() const
{
    return m_confidenceThreshold ? m_confidenceThreshold->value() : 0;
}

int SettingsDialog::fontResultLimit() const
{
    return m_fontResultLimit ? m_fontResultLimit->value() : et::kDefaultFontResultLimit;
}

bool SettingsDialog::ocrEnhanceImage() const
{
    return m_enhanceOcrCheck ? m_enhanceOcrCheck->isChecked() : true;
}

bool SettingsDialog::onlineOnlyFonts() const
{
    return m_onlineOnlyCheck ? !m_onlineOnlyCheck->isChecked() : et::onlineOnlyFonts();
}
