#include "MainWindow.h"

#include "ImageView.h"
#include "SettingsDialog.h"

#include "core/ImageLoader.h"
#include "core/SecureStore.h"

#include <QAction>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QCoreApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QDoubleSpinBox>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QPainter>
#include <QGroupBox>
#include <QHash>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QElapsedTimer>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QLayoutItem>
#include <QScrollArea>
#include <QThread>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTextEdit>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <thread>

#include "OnlineFonts.h"

namespace {

/// Look de la ventana: tarjetas blancas sobre un fondo gris claro y un azul
/// de acento para la acción principal.
QString appStyleSheet()
{
    return QStringLiteral(R"(
QMainWindow, QDialog { background: #f3f5f9; }
QMenuBar { background: #ffffff; border-bottom: 1px solid #e2e6ee; padding: 2px 6px; }
QMenuBar::item { padding: 5px 10px; border-radius: 5px; background: transparent; }
QMenuBar::item:selected { background: #eef2f9; }
QMenuBar::item:pressed { background: #e3e9f4; }
QToolBar { background: #ffffff; border: none; border-bottom: 1px solid #e2e6ee;
           padding: 4px 8px; spacing: 4px; }
QToolBar QToolButton { padding: 6px 10px; border-radius: 7px; color: #1d2330; }
QToolBar QToolButton:hover { background: #eef2f9; }
QToolBar QToolButton:pressed { background: #e3e9f4; }
QToolBar QToolButton#primaryButton { background: #2f6fed; color: #ffffff;
                                    font-weight: 600; padding: 7px 14px; }
QToolBar QToolButton#primaryButton:hover { background: #275fd6; }
QGroupBox { background: #ffffff; border: 1px solid #e2e6ee; border-radius: 10px;
            margin-top: 12px; padding: 4px 10px 4px 10px; }
QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left;
                   left: 10px; top: 2px; padding: 0 4px; background: #ffffff;
                   color: #5b6475; font-weight: 600; }
QComboBox, QLineEdit, QTextEdit, QPlainTextEdit { background: #ffffff;
    border: 1px solid #d7dce6; border-radius: 6px; padding: 3px 8px;
    selection-background-color: #2f6fed; selection-color: #ffffff; }
QComboBox:focus, QLineEdit:focus, QTextEdit:focus { border: 1px solid #2f6fed; }
QComboBox { min-height: 22px; }
QTextEdit { font-size: 10pt; }
QComboBox::drop-down { border: none; width: 22px; }
QPushButton { background: #ffffff; border: 1px solid #d7dce6; border-radius: 6px;
              padding: 5px 10px; }
QPushButton:hover { background: #f1f4f9; }
QPushButton:pressed { background: #e5eaf3; }
QPushButton:disabled { color: #9aa3b2; background: #f6f7fa; }
QListWidget { background: #ffffff; border: 1px solid #e2e6ee; border-radius: 8px;
              padding: 4px; }
QListWidget::item { padding: 3px 8px; border-radius: 6px; }
QListWidget::item:selected { background: #e8f0ff; color: #14387a; }
QListWidget::item:hover { background: #f2f6fd; }
QSplitter::handle { background: #e7ebf2; }
QSplitter::handle:horizontal { width: 6px; }
QSplitter::handle:vertical { height: 6px; }
QStatusBar { background: #ffffff; border-top: 1px solid #e2e6ee; }
QProgressBar { border: 1px solid #d7dce6; border-radius: 6px; background: #ffffff;
               text-align: center; }
QProgressBar::chunk { background: #2f6fed; border-radius: 5px; }
QLabel#fieldLabel { color: #5b6475; font-size: 9pt; font-weight: 600; }
QLabel#hintLabel { color: #5b6475; }
QLabel#panelTitle { color: #3a4353; font-size: 10pt; font-weight: 600; }
QWidget#fontsPanel { background: #ffffff; border-top: 1px solid #e2e6ee; }
QDockWidget::title { background: #ffffff; padding: 8px 10px; color: #3a4353;
                     font-size: 10pt; font-weight: 600; border: 1px solid #e2e6ee;
                     border-bottom: none; border-top-left-radius: 10px;
                     border-top-right-radius: 10px; }
QScrollArea { border: none; background: transparent; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: #cdd4e0; border-radius: 4px; min-height: 24px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: #cdd4e0; border-radius: 4px; min-width: 24px; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::handle:hover { background: #aeb8c8; }
QTabWidget::pane { border: 1px solid #e2e6ee; border-radius: 8px; background: #ffffff;
                   top: -1px; }
QTabBar::tab { background: transparent; color: #5b6475; padding: 7px 16px;
               margin-right: 4px; border-radius: 6px; }
QTabBar::tab:selected { background: #ffffff; color: #14387a; font-weight: 600; }
QTabBar::tab:hover:!selected { background: #eef2f9; }
QCheckBox { spacing: 8px; }
QToolTip { background: #1d2330; color: #ffffff; border: none; padding: 5px 7px;
           border-radius: 4px; }
)");
}

/// Extensiones que la ventana sabe abrir al soltarlas sobre ella.
bool isDroppableFile(const QString &path)
{
    static const QStringList suffixes = {QStringLiteral("png"),  QStringLiteral("jpg"),
                                         QStringLiteral("jpeg"), QStringLiteral("webp"),
                                         QStringLiteral("bmp"),  QStringLiteral("gif"),
                                         QStringLiteral("json")};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

/// Primer archivo local admitido de un arrastre, o vacío si no hay ninguno.
QString droppedLocalFile(const QMimeData *data)
{
    if (!data || !data->hasUrls())
        return {};
    for (const QUrl &url : data->urls()) {
        if (url.isLocalFile() && isDroppableFile(url.toLocalFile()))
            return url.toLocalFile();
    }
    return {};
}

/// Dibuja el texto con una fuente instalada para poder comparar la forma.
QImage renderFontSample(const QString &family, const QString &style, const QString &text,
                        int maxWidth = 200)
{
    // Una muestra corta y en dos líneas se lee; el texto entero en una línea
    // se quedaba en una raya de un píxel al escalarlo al ancho del panel.
    QFont font = QFontDatabase::font(family, style, 12);
    font.setPixelSize(17);
    QImage canvas(qMax(120, maxWidth), 56, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::white);
    QString sample = text.simplified();
    if (sample.size() > 26)
        sample = sample.left(25) + QStringLiteral("…");
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setFont(font);
    painter.setPen(Qt::black);
    painter.drawText(QRect(6, 3, canvas.width() - 12, canvas.height() - 6),
                     Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, sample);
    painter.end();
    return canvas;
}

QString shortText(const QString &text, int limit = 46)
{
    QString single = text.simplified();
    if (single.isEmpty())
        return QStringLiteral("(sin texto)");
    if (single.size() > limit)
        single = single.left(limit - 1) + QStringLiteral("…");
    return single;
}

QString statusMark(et::BlockStatus status)
{
    switch (status) {
    case et::BlockStatus::Reviewed:
        return QStringLiteral("✓");
    case et::BlockStatus::Skipped:
        return QStringLiteral("–");
    case et::BlockStatus::Pending:
        break;
    }
    return QStringLiteral("•");
}

QString languageDisplayName(const QString &code)
{
    static const QHash<QString, QString> names = {
        {QStringLiteral("auto"), QObject::tr("Automático")},
        {QStringLiteral("en"), QObject::tr("Inglés")},
        {QStringLiteral("es"), QObject::tr("Español")},
        {QStringLiteral("fr"), QObject::tr("Francés")},
        {QStringLiteral("de"), QObject::tr("Alemán")},
        {QStringLiteral("it"), QObject::tr("Italiano")},
        {QStringLiteral("pt"), QObject::tr("Portugués")},
        {QStringLiteral("ja"), QObject::tr("Japonés")},
        {QStringLiteral("ko"), QObject::tr("Coreano")},
        {QStringLiteral("zh"), QObject::tr("Chino")},
        {QStringLiteral("ru"), QObject::tr("Ruso")},
    };
    const auto it = names.constFind(code);
    return it != names.constEnd() ? it.value() : code.toUpper();
}

} // namespace

QString komaAppStyleSheet()
{
    return appStyleSheet();
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setAcceptDrops(true);
    setStyleSheet(appStyleSheet());
    loadPlugins();
    buildActions();
    buildMenus();
    buildUi();
    refreshProviderCombos();
    refreshBlockList();
    updateWindowTitle();
    // Cabe en una pantalla de 1366 × 768, también con la barra de tareas.
    setMinimumSize(1040, 620);
    resize(1340, 700);

    // La carpeta de tipografías propias se registra en la primera sugerencia
    // y al guardar Ajustes, no al arrancar: con una biblioteca grande, cargarla
    // aquí retrasaría la ventana sin que el usuario la haya pedido todavía.
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (droppedLocalFile(event->mimeData()).isEmpty())
        return;
    event->acceptProposedAction();
}

void MainWindow::dragMoveEvent(QDragMoveEvent *event)
{
    if (droppedLocalFile(event->mimeData()).isEmpty())
        return;
    event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *event)
{
    const QString path = droppedLocalFile(event->mimeData());
    if (path.isEmpty())
        return;
    event->acceptProposedAction();
    if (m_busy) {
        statusBar()->showMessage(tr("Espera a que termine el trabajo en curso."), 4000);
        return;
    }
    if (!maybeSave())
        return;
    openPath(path);
}

void MainWindow::applyFontLibrary(bool interactive)
{
    // El plugin implementa dos interfaces Qt: se pasa por QObject para usar el
    // metaobjeto, que funciona también a través del límite de la DLL.
    auto *host = qobject_cast<et::IFontLibraryHost *>(
        dynamic_cast<QObject *>(m_plugins.fontMatchers().value(0)));
    if (!host)
        return;

    const QStringList directories = QSettings().value(QStringLiteral("fonts/libraryDirs"))
                                        .toString()
                                        .split(QLatin1Char(';'), Qt::SkipEmptyParts);
    QStringList cleaned;
    for (const QString &directory : directories) {
        if (!directory.trimmed().isEmpty())
            cleaned << directory.trimmed();
    }
    // Las descargadas se suman a la carpeta del usuario solo durante esta
    // sesión; no tocan sus ajustes. Solo entra la subcarpeta de cada sitio
    // marcado en Ajustes → Tipografías: un sitio desmarcado no aporta fuentes.
    for (const QString &onlineDir : et::onlineFontsDirectories(et::enabledFontProviders())) {
        if (!cleaned.contains(onlineDir))
            cleaned << onlineDir;
    }

    QString error;
    const bool ok = host->setExtraFontDirectories(cleaned, &error);
    m_fontLibraryApplied = true;
    if (!cleaned.isEmpty() && !ok) {
        const QString message = tr("No se pudo leer la carpeta de tipografías:\n%1")
                                    .arg(error);
        if (interactive)
            QMessageBox::warning(this, tr("Carpeta de tipografías"), message);
        else
            qWarning("%s", qUtf8Printable(message));
    }
    if (cleaned.isEmpty())
        statusBar()->showMessage(tr("Sin carpeta de tipografías propia: solo catálogo y sistema."), 5000);
    else if (ok)
        statusBar()->showMessage(tr("Tipografías propias: %1 archivos, %2 familias de %3.")
                                     .arg(host->extraFontFileCount())
                                     .arg(host->extraFamilyCount())
                                     .arg(QDir::toNativeSeparators(cleaned.join(QStringLiteral("; ")))),
                                 9000);
}

void MainWindow::loadPlugins()
{
    const QString directory = QCoreApplication::applicationDirPath() + QStringLiteral("/plugins");
    m_plugins.loadFromDirectory(directory);
    for (const QString &diagnostic : m_plugins.diagnostics())
        qWarning("%s", qUtf8Printable(diagnostic));
}

void MainWindow::buildActions()
{
    m_addRegionAction = new QAction(tr("Añadir región"), this);
    m_addRegionAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+R")));
    connect(m_addRegionAction, &QAction::triggered, this, &MainWindow::beginAddRegion);

    m_readRegionAction = new QAction(tr("Leer región con OCR"), this);
    m_readRegionAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+R")));
    connect(m_readRegionAction, &QAction::triggered, this, &MainWindow::rereadSelectedBlock);

    m_removeBlockAction = new QAction(tr("Eliminar bloque"), this);
    m_removeBlockAction->setShortcut(QKeySequence::Delete);
    connect(m_removeBlockAction, &QAction::triggered, this, &MainWindow::removeSelectedBlock);

    m_splitBlockAction = new QAction(tr("Separar bloque en líneas"), this);
    m_splitBlockAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+L")));
    m_splitBlockAction->setToolTip(
        tr("Si la agrupación de un globo no sirve, vuelve a leer la zona y deja una línea por bloque."));
    connect(m_splitBlockAction, &QAction::triggered, this, &MainWindow::splitSelectedBlock);

    m_moveUpAction = new QAction(tr("Subir en el orden de lectura"), this);
    m_moveUpAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Up")));
    connect(m_moveUpAction, &QAction::triggered, this, &MainWindow::moveBlockUp);

    m_moveDownAction = new QAction(tr("Bajar en el orden de lectura"), this);
    m_moveDownAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Down")));
    connect(m_moveDownAction, &QAction::triggered, this, &MainWindow::moveBlockDown);

    m_reviewAction = new QAction(tr("Marcar como revisado"), this);
    connect(m_reviewAction, &QAction::triggered, this, &MainWindow::toggleReviewed);

    m_newSceneAction = new QAction(tr("Nueva escena para este bloque"), this);
    m_newSceneAction->setToolTip(
        tr("Asigna el bloque a una escena nueva: se traduce con los bloques que tengan ese mismo número de escena."));
    connect(m_newSceneAction, &QAction::triggered, this, &MainWindow::newSceneForSelectedBlock);
}

void MainWindow::buildMenus()
{
    QMenu *fileMenu = menuBar()->addMenu(tr("&Archivo"));

    auto *openImageAction = fileMenu->addAction(tr("Abrir imagen…"));
    openImageAction->setShortcut(QKeySequence::Open);
    connect(openImageAction, &QAction::triggered, this, &MainWindow::openImage);

    auto *openProjectAction = fileMenu->addAction(tr("Abrir proyecto…"));
    openProjectAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+O")));
    connect(openProjectAction, &QAction::triggered, this, &MainWindow::openProject);

    fileMenu->addSeparator();
    auto *saveAction = fileMenu->addAction(tr("Guardar proyecto…"));
    saveAction->setShortcut(QKeySequence::Save);
    connect(saveAction, &QAction::triggered, this, [this] { saveProject(); });

    auto *saveAsAction = fileMenu->addAction(tr("Guardar proyecto como…"));
    saveAsAction->setShortcut(QKeySequence::SaveAs);
    connect(saveAsAction, &QAction::triggered, this, [this] { saveProjectAs(); });

    fileMenu->addSeparator();
    auto *exportReportAction = fileMenu->addAction(tr("Exportar informe (.txt)…"));
    exportReportAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+E")));
    connect(exportReportAction, &QAction::triggered, this, &MainWindow::exportReport);

    auto *exportTranslationsAction = fileMenu->addAction(tr("Exportar solo traducciones (.txt)…"));
    exportTranslationsAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+E")));
    connect(exportTranslationsAction, &QAction::triggered, this, &MainWindow::exportTranslations);

    fileMenu->addSeparator();
    auto *settingsAction = fileMenu->addAction(tr("Ajustes…"));
    settingsAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+,")));
    connect(settingsAction, &QAction::triggered, this, &MainWindow::showSettings);

    fileMenu->addSeparator();
    auto *quitAction = fileMenu->addAction(tr("Salir"));
    quitAction->setShortcut(QKeySequence::Quit);
    connect(quitAction, &QAction::triggered, this, &QWidget::close);

    QMenu *analysisMenu = menuBar()->addMenu(tr("&Análisis"));
    auto *detectAction = analysisMenu->addAction(tr("Detectar texto"));
    detectAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+D")));
    connect(detectAction, &QAction::triggered, this, &MainWindow::runDetection);

    auto *translateAllAction = analysisMenu->addAction(tr("Traducir todo"));
    translateAllAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+T")));
    connect(translateAllAction, &QAction::triggered, this, &MainWindow::translateAll);

    auto *translateOneAction = analysisMenu->addAction(tr("Traducir bloque seleccionado"));
    translateOneAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+T")));
    translateOneAction->setToolTip(tr("Traduce solo la viñeta seleccionada (Ctrl+Shift+T)"));
    translateOneAction->setStatusTip(tr("Traduce solo el bloque elegido en el visor."));
    connect(translateOneAction, &QAction::triggered, this, &MainWindow::translateSelected);

    auto *fontsAction = analysisMenu->addAction(tr("Sugerir tipografía del bloque"));
    fontsAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+F")));
    connect(fontsAction, &QAction::triggered, this, &MainWindow::suggestFonts);

    auto *onlineFontsAction = analysisMenu->addAction(tr("Buscar tipografías en línea…"));
    onlineFontsAction->setStatusTip(tr(
        "Google Fonts / The League of Moveable Type / indestructible type (OFL, uso comercial sí), DaFont (licencia por fuente, muchas solo uso personal, NO apto comercial sin permiso) y Font Squirrel (verificado comercial)."));
    connect(onlineFontsAction, &QAction::triggered, this, &MainWindow::searchOnlineFonts);

    // Las acciones de bloque no van en Análisis: se repiten en el desplegable
    // «Editar» y en el menú contextual de la lista. Aquí se registran en la
    // ventana para que sus atajos sigan activos sin ocupar un menú.
    for (QAction *action : {m_addRegionAction, m_readRegionAction, m_removeBlockAction,
                            m_splitBlockAction, m_moveUpAction, m_moveDownAction,
                            m_reviewAction, m_newSceneAction})
        addAction(action);

    QMenu *helpMenu = menuBar()->addMenu(tr("A&yuda"));
    auto *aboutAction = helpMenu->addAction(tr("Acerca de Koma"));
    connect(aboutAction, &QAction::triggered, this, &MainWindow::showAbout);

    auto *toolbar = addToolBar(tr("Principal"));
    toolbar->setObjectName(QStringLiteral("mainToolBar"));
    toolbar->setMovable(false);
    toolbar->setIconSize(QSize(18, 18));
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    // La barra solo lleva el flujo principal. Guardar y exportar viven en
    // Archivo; editar los bloques, en el desplegable y en el menú contextual.
    toolbar->addAction(openImageAction);
    toolbar->addSeparator();
    toolbar->addAction(detectAction);
    if (auto *button = qobject_cast<QToolButton *>(toolbar->widgetForAction(detectAction)))
        button->setObjectName(QStringLiteral("primaryButton"));
    toolbar->addAction(translateAllAction);
    // Botón aparte para traducir solo la viñeta elegida: cada motor traduce
    // distinto y así se puede probar sin tocar el resto de la página.
    toolbar->addAction(translateOneAction);
    toolbar->addSeparator();

    // Desplegable «Editar»: las mismas acciones que el menú contextual de la
    // lista de bloques, sin botones sueltos en la tarjeta.
    auto *editButton = new QToolButton(toolbar);
    editButton->setObjectName(QStringLiteral("editMenuButton"));
    editButton->setText(tr("Editar"));
    editButton->setPopupMode(QToolButton::InstantPopup);
    auto *editMenu = new QMenu(editButton);
    editMenu->addAction(m_addRegionAction);
    editMenu->addAction(m_readRegionAction);
    editMenu->addSeparator();
    editMenu->addAction(m_splitBlockAction);
    editMenu->addAction(m_removeBlockAction);
    editMenu->addSeparator();
    editMenu->addAction(m_moveUpAction);
    editMenu->addAction(m_moveDownAction);
    editMenu->addAction(m_reviewAction);
    editMenu->addSeparator();
    editMenu->addAction(m_newSceneAction);
    editButton->setMenu(editMenu);
    toolbar->addWidget(editButton);
    toolbar->addSeparator();

    // Panel extra de tipografías: oculto hasta que se pide aquí arriba.
    m_fontsDockAction = toolbar->addAction(tr("Tipografías"));
    m_fontsDockAction->setCheckable(true);
    m_fontsDockAction->setToolTip(tr("Muestra u oculta el panel de tipografías."));
    m_fontsDockAction->setStatusTip(
        tr("Abre el panel con las fuentes parecidas al bloque seleccionado."));
}

void MainWindow::buildUi()
{
    m_view = new ImageView(this);

    // La ventana solo elige el motor de traducción: es lo que se cambia a
    // menudo. OCR, exportación e idiomas viven en Ajustes; sus combos siguen
    // aquí, ocultos, porque el resto del código lee su selección.
    auto *providerBox = new QGroupBox(tr("Traducción"), this);
    auto *providerRow = new QHBoxLayout(providerBox);
    providerRow->setContentsMargins(10, 2, 10, 4);
    providerRow->setSpacing(8);
    m_ocrCombo = new QComboBox(this);
    m_translationCombo = new QComboBox(providerBox);
    m_exporterCombo = new QComboBox(this);
    m_ocrLangCombo = new QComboBox(this);
    m_sourceLangCombo = new QComboBox(this);
    m_targetLangCombo = new QComboBox(this);
    for (QComboBox *combo : {m_ocrCombo, m_translationCombo, m_exporterCombo, m_ocrLangCombo,
                             m_sourceLangCombo, m_targetLangCombo}) {
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(7);
        combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        // El nombre completo, también cuando el ancho del panel lo recorta.
        connect(combo, &QComboBox::currentTextChanged, combo,
                [combo](const QString &text) { combo->setToolTip(text); });
    }
    for (QComboBox *combo : {m_ocrCombo, m_exporterCombo, m_ocrLangCombo, m_sourceLangCombo,
                             m_targetLangCombo})
        combo->hide();
    m_translationCombo->setMinimumWidth(240);

    auto *translationLabel = new QLabel(tr("Traducir con:"), providerBox);
    translationLabel->setObjectName(QStringLiteral("fieldLabel"));
    providerRow->addWidget(translationLabel);
    providerRow->addWidget(m_translationCombo, 1);
    providerBox->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);

    connect(m_ocrLangCombo, &QComboBox::currentIndexChanged, this, [this] {
        if (m_updatingUi)
            return;
        QSettings().setValue(QStringLiteral("ocr/language"), m_ocrLangCombo->currentData());
    });
    connect(m_sourceLangCombo, &QComboBox::currentIndexChanged, this, &MainWindow::onLanguagesChanged);
    connect(m_targetLangCombo, &QComboBox::currentIndexChanged, this, &MainWindow::onLanguagesChanged);
    connect(m_translationCombo, &QComboBox::currentIndexChanged, this,
            &MainWindow::refreshLanguageCombos);

    m_blockList = new QListWidget(this);
    m_blockList->setSelectionMode(QAbstractItemView::SingleSelection);
    // Una línea por bloque, con puntos suspensivos en vez de texto cortado.
    m_blockList->setTextElideMode(Qt::ElideRight);
    m_blockList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // Dos filas visibles con la ventana mínima; el resto se desplaza.
    m_blockList->setMinimumHeight(44);
    connect(m_blockList, &QListWidget::currentRowChanged, this, &MainWindow::onBlockListSelectionChanged);
    // Menú contextual: las acciones de bloque, sin botones fijos al lado.
    m_blockList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_blockList, &QListWidget::customContextMenuRequested, this,
            [this](const QPoint &position) {
                if (QListWidgetItem *item = m_blockList->itemAt(position))
                    m_blockList->setCurrentItem(item);
                QMenu menu(this);
                menu.addAction(m_addRegionAction);
                menu.addAction(m_readRegionAction);
                menu.addSeparator();
                menu.addAction(m_splitBlockAction);
                menu.addAction(m_removeBlockAction);
                menu.addSeparator();
                menu.addAction(m_moveUpAction);
                menu.addAction(m_moveDownAction);
                menu.addAction(m_reviewAction);
                menu.addSeparator();
                menu.addAction(m_newSceneAction);
                menu.exec(m_blockList->viewport()->mapToGlobal(position));
            });

    // Tarjeta sin título: «Block 1 of 2» ya encabeza el contenido. El marco de
    // QGroupBox reserva 12 px de margen superior que aquí hacen falta abajo.
    auto *detailsBox = new QFrame(this);
    detailsBox->setObjectName(QStringLiteral("detailsCard"));
    detailsBox->setStyleSheet(QStringLiteral(
        "QFrame#detailsCard { background: #ffffff; border: 1px solid #e2e6ee; "
        "border-radius: 10px; }"));
    auto *detailsLayout = new QVBoxLayout(detailsBox);
    detailsLayout->setContentsMargins(8, 6, 8, 6);
    detailsLayout->setSpacing(2);
    auto makeFieldLabel = [detailsBox](const QString &text) {
        auto *label = new QLabel(text, detailsBox);
        label->setObjectName(QStringLiteral("fieldLabel"));
        return label;
    };
    m_coordsLabel = new QLabel(tr("Sin bloque seleccionado"), detailsBox);
    m_coordsLabel->setWordWrap(false);
    m_coordsLabel->setTextFormat(Qt::RichText);
    detailsLayout->addWidget(m_coordsLabel);

    // Inclinación del bloque: el mismo ángulo se puede cambiar arrastrando el
    // tirador redondo del visor. El OCR y las tipografías leen la zona
    // enderezada, así que una región manual ladeada se escanea igual que una
    // detectada.
    auto *angleRow = new QHBoxLayout();
    angleRow->setContentsMargins(0, 0, 0, 0);
    angleRow->setSpacing(6);
    auto *angleLabel = makeFieldLabel(tr("Inclinación"));
    m_angleSpin = new QDoubleSpinBox(detailsBox);
    m_angleSpin->setObjectName(QStringLiteral("blockAngleSpin"));
    m_angleSpin->setRange(-90.0, 90.0);
    m_angleSpin->setDecimals(1);
    m_angleSpin->setSingleStep(1.0);
    m_angleSpin->setSuffix(QStringLiteral("°"));
    m_angleSpin->setToolTip(tr("Gira el bloque alrededor de su centro. El OCR y la "
                               "comparación de tipografías leen la zona enderezada."));
    m_angleSpin->setEnabled(false);
    angleRow->addWidget(angleLabel);
    angleRow->addStretch(1);
    angleRow->addWidget(m_angleSpin);
    detailsLayout->addLayout(angleRow);
    connect(m_angleSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            &MainWindow::onBlockAngleChanged);

    // Escena del bloque: los bloques con el mismo número se traducen juntos y
    // usan las frases anteriores como contexto. Editable por si la escena
    // cambia a mitad de página.
    auto *sceneRow = new QHBoxLayout();
    sceneRow->setContentsMargins(0, 0, 0, 0);
    sceneRow->setSpacing(6);
    auto *sceneLabel = makeFieldLabel(tr("Escena"));
    m_sceneSpin = new QSpinBox(detailsBox);
    m_sceneSpin->setObjectName(QStringLiteral("blockSceneSpin"));
    m_sceneSpin->setRange(1, 99);
    m_sceneSpin->setToolTip(tr("Los bloques de la misma escena se traducen juntos y usan "
                               "las frases anteriores como contexto."));
    m_sceneSpin->setEnabled(false);
    sceneRow->addWidget(sceneLabel);
    sceneRow->addStretch(1);
    sceneRow->addWidget(m_sceneSpin);
    detailsLayout->addLayout(sceneRow);
    connect(m_sceneSpin, QOverload<int>::of(&QSpinBox::valueChanged), this,
            &MainWindow::onBlockSceneChanged);

    // Los dos cuadros crecen con el panel: la traducción suele ser más larga
    // que el original y antes se quedaba cortada abajo.
    detailsLayout->addWidget(makeFieldLabel(tr("Transcripción")));
    m_originalEdit = new QTextEdit(detailsBox);
    m_originalEdit->setObjectName(QStringLiteral("transcriptionEdit"));
    m_originalEdit->setAcceptRichText(false);
    // La transcripción tiene prioridad: recibe más alto que la traducción.
    m_originalEdit->setMinimumHeight(105);
    m_originalEdit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    detailsLayout->addWidget(m_originalEdit, 1);

    // Otras lecturas del OCR de la misma línea: el usuario pulsa una y pasa a
    // ser la transcripción. Solo aparece si el bloque trae alternativas.
    m_alternativesBox = new QWidget(detailsBox);
    auto *alternativesLayout = new QVBoxLayout(m_alternativesBox);
    alternativesLayout->setContentsMargins(0, 0, 0, 0);
    alternativesLayout->setSpacing(2);
    auto *alternativesLabel =
        new QLabel(tr("Otras lecturas del OCR (pulsa una para usarla)"), m_alternativesBox);
    alternativesLabel->setObjectName(QStringLiteral("fieldLabel"));
    alternativesLayout->addWidget(alternativesLabel);
    m_alternativesList = new QListWidget(m_alternativesBox);
    m_alternativesList->setObjectName(QStringLiteral("ocrAlternativesList"));
    m_alternativesList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_alternativesList->setTextElideMode(Qt::ElideRight);
    m_alternativesList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    alternativesLayout->addWidget(m_alternativesList);
    m_alternativesBox->hide();
    detailsLayout->addWidget(m_alternativesBox);
    connect(m_alternativesList, &QListWidget::itemClicked, this,
            [this](QListWidgetItem *item) {
                const int index = currentIndex();
                et::TextBlock *block = m_document.blockAt(index);
                if (!block || !item)
                    return;
                const QString chosen = item->data(Qt::UserRole).toString();
                if (chosen.isEmpty() || chosen == block->text)
                    return;
                m_document.setBlockText(index, chosen, true);
                block = m_document.blockAt(index);
                if (block)
                    block->ocrText = chosen;
                refreshBlockList(index);
                refreshBlockDetails();
                updateWindowTitle();
                statusBar()->showMessage(
                    tr("Lectura alternativa aplicada. Revisa la transcripción."), 5000);
            });

    detailsLayout->addWidget(makeFieldLabel(tr("Traducción")));
    m_translationEdit = new QTextEdit(detailsBox);
    m_translationEdit->setObjectName(QStringLiteral("translationEdit"));
    m_translationEdit->setAcceptRichText(false);
    m_translationEdit->setMinimumHeight(105);
    m_translationEdit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    detailsLayout->addWidget(m_translationEdit, 1);

    // Las tipografías van debajo del visor, en la misma columna: así a 1040 px
    // de ancho caben la imagen, la lectura y las muestras a la vez.
    auto *fontsPanel = new QWidget(this);
    fontsPanel->setObjectName(QStringLiteral("fontsPanel"));
    auto *fontsLayout = new QVBoxLayout(fontsPanel);
    fontsLayout->setContentsMargins(10, 8, 10, 10);
    fontsLayout->setSpacing(6);
    auto *fontsTitle = new QLabel(tr("Tipografías"), fontsPanel);
    fontsTitle->setObjectName(QStringLiteral("panelTitle"));
    fontsLayout->addWidget(fontsTitle);
    auto *fontsButton = new QPushButton(tr("Sugerir tipografía de este bloque"), fontsPanel);
    fontsLayout->addWidget(fontsButton);
    connect(fontsButton, &QPushButton::clicked, this, &MainWindow::suggestFonts);

    m_fontsLabel = new QLabel(tr("Sin sugerencias todavía."), fontsPanel);
    m_fontsLabel->setWordWrap(true);
    m_fontsLabel->setOpenExternalLinks(true);
    m_fontsLabel->setTextFormat(Qt::RichText);
    fontsLayout->addWidget(m_fontsLabel);

    // Conjunto de candidatas: nombre y muestra de cada fuente, en una lista
    // desplazable para que quepan muchas comparaciones a la vez.
    m_fontScroll = new QScrollArea(fontsPanel);
    m_fontScroll->setObjectName(QStringLiteral("fontScroll"));
    m_fontScroll->setWidgetResizable(true);
    m_fontScroll->setFrameShape(QFrame::NoFrame);
    m_fontScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // El panel se puede encoger: la lista tiene su propia barra y las filas
    // nunca se cortan por abajo.
    m_fontScroll->setMinimumHeight(140);
    m_fontList = new QWidget(m_fontScroll);
    m_fontList->setObjectName(QStringLiteral("fontList"));
    m_fontListLayout = new QVBoxLayout(m_fontList);
    m_fontListLayout->setContentsMargins(0, 0, 0, 0);
    m_fontListLayout->setSpacing(4);
    m_fontScroll->setWidget(m_fontList);
    fontsLayout->addWidget(m_fontScroll, 1);

    fontsPanel->hide();
    if (m_fontsDockAction)
        connect(m_fontsDockAction, &QAction::toggled, this, &MainWindow::toggleFontsPanel);

    connect(m_originalEdit, &QTextEdit::textChanged, this, &MainWindow::onOriginalEdited);
    connect(m_translationEdit, &QTextEdit::textChanged, this, &MainWindow::onTranslationEdited);

    auto *blockSection = new QFrame(this);
    blockSection->setObjectName(QStringLiteral("blocksCard"));
    blockSection->setStyleSheet(QStringLiteral(
        "QFrame#blocksCard { background: #ffffff; border: 1px solid #e2e6ee; "
        "border-radius: 10px; }"));
    auto *blockLayout = new QVBoxLayout(blockSection);
    blockLayout->setContentsMargins(10, 6, 10, 6);
    blockLayout->setSpacing(4);
    auto *blockRow = new QHBoxLayout;
    blockRow->setContentsMargins(0, 0, 0, 0);
    blockRow->setSpacing(6);
    blockRow->addWidget(m_blockList, 1);
    blockLayout->addLayout(blockRow, 1);

    // Proveedores y lista de bloques arriba; el detalle queda fijo abajo. La
    // transcripción y la traducción se leen siempre, sin buscarlas.
    auto *topPanel = new QWidget(this);
    auto *topLayout = new QVBoxLayout(topPanel);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(6);
    topLayout->addWidget(providerBox);
    topLayout->addWidget(blockSection, 1);

    // Dos zonas redimensionables: arriba proveedores y bloques, abajo el
    // detalle. El mínimo del detalle cubre etiquetas y los dos cuadros.
    auto *rightSplitter = new QSplitter(Qt::Vertical, this);
    rightSplitter->setObjectName(QStringLiteral("rightSplitter"));
    rightSplitter->setChildrenCollapsible(false);
    rightSplitter->addWidget(topPanel);
    rightSplitter->addWidget(detailsBox);
    // El alto sobrante va a la lectura, no a la lista de bloques.
    rightSplitter->setStretchFactor(0, 0);
    rightSplitter->setStretchFactor(1, 1);
    rightSplitter->setSizes({190, 400});
    blockSection->setMinimumHeight(0);
    detailsBox->setMinimumHeight(281);

    auto *rightPanel = new QWidget(this);
    rightPanel->setMinimumWidth(660);
    auto *rightLayout = new QVBoxLayout(rightPanel);
    rightLayout->setContentsMargins(10, 6, 10, 10);
    rightLayout->setSpacing(0);
    rightLayout->addWidget(rightSplitter);

    auto *leftSplitter = new QSplitter(Qt::Vertical, this);
    leftSplitter->setObjectName(QStringLiteral("leftSplitter"));
    leftSplitter->setChildrenCollapsible(false);
    leftSplitter->addWidget(m_view);
    leftSplitter->addWidget(fontsPanel);
    leftSplitter->setStretchFactor(0, 1);
    leftSplitter->setStretchFactor(1, 2);
    // La imagen cede alto a las muestras: con 620 px hay que ver varias filas.
    leftSplitter->setSizes({160, 360});

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(leftSplitter);
    splitter->addWidget(rightPanel);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    splitter->setSizes({760, 560});

    setCentralWidget(splitter);

    m_progress = new QProgressBar(this);
    m_progress->setObjectName(QStringLiteral("progressBar"));
    m_progress->setRange(0, 0);
    m_progress->setMaximumWidth(160);
    m_progress->hide();
    statusBar()->addPermanentWidget(m_progress);

    m_cancelButton = new QPushButton(tr("Cancelar"), this);
    m_cancelButton->setObjectName(QStringLiteral("cancelButton"));
    m_cancelButton->setEnabled(false);
    m_cancelButton->setToolTip(
        tr("Detiene el trabajo en la siguiente etapa segura."));
    statusBar()->addPermanentWidget(m_cancelButton);
    connect(m_cancelButton, &QPushButton::clicked, this, &MainWindow::cancelCurrentWork);

    // Icono discreto de Ko-fi en la esquina de la barra de estado,
    // sin texto: solo el icono de la taza.
    auto *kofiButton = new QPushButton(this);
    kofiButton->setObjectName(QStringLiteral("kofiButton"));
    kofiButton->setFlat(true);
    kofiButton->setCursor(Qt::PointingHandCursor);
    kofiButton->setToolTip(tr("Apoyar en Ko-fi"));
    kofiButton->setIcon(QIcon(QStringLiteral(":/icons/kofi-icon.png")));
    kofiButton->setIconSize(QSize(20, 20));
    kofiButton->setFixedSize(24, 24);
    kofiButton->setStyleSheet(
        QStringLiteral("QPushButton { border: none; background: transparent; padding: 0px; }"));
    connect(kofiButton, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://ko-fi.com/Y8Y6ISA5W")));
    });
    statusBar()->addPermanentWidget(kofiButton);

    statusBar()->showMessage(tr("Listo. Abre una imagen para empezar."));

    connect(m_view, &ImageView::blockSelected, this, &MainWindow::onBlockSelected);
    connect(m_view, &ImageView::blockGeometryChanged, this, &MainWindow::onBlockGeometryChanged);
    connect(m_view, &ImageView::regionCreated, this, &MainWindow::onRegionCreated);
    connect(m_view, &ImageView::zoomChanged, this, [this](double percent) {
        statusBar()->showMessage(tr("Zoom: %1%").arg(qRound(percent)), 1500);
    });

    refreshBlockDetails();
}

void MainWindow::refreshProviderCombos()
{
    m_ocrCombo->clear();
    for (et::IOcrProvider *provider : m_plugins.ocrProviders())
        m_ocrCombo->addItem(provider->displayName(), provider->id());
    {
        QSettings saved;
        const int index = m_ocrCombo->findData(
            saved.value(QStringLiteral("ocr/provider"), QStringLiteral("onnx-ocr")));
        if (index >= 0)
            m_ocrCombo->setCurrentIndex(index);
    }

    // Idioma del OCR: la lista del proveedor, que ya omite los idiomas sin
    // modelo instalado. Se conserva la selección, o la guardada en Ajustes.
    auto fillOcrLanguages = [this]() {
        const QString previous = m_ocrLangCombo->currentData().toString();
        et::IOcrProvider *provider = m_plugins.ocrProvider(m_ocrCombo->currentData().toString());
        QStringList languages = provider ? provider->languages() : QStringList();
        if (languages.isEmpty())
            languages = {QStringLiteral("auto")};
        const QString saved =
            QSettings().value(QStringLiteral("ocr/language"), QStringLiteral("auto")).toString();
        m_updatingUi = true;
        m_ocrLangCombo->clear();
        for (const QString &code : languages)
            m_ocrLangCombo->addItem(languageDisplayName(code), code);
        int index = m_ocrLangCombo->findData(previous.isEmpty() ? saved : previous);
        if (index < 0)
            index = m_ocrLangCombo->findData(saved);
        if (index < 0)
            index = 0;
        m_ocrLangCombo->setCurrentIndex(index);
        m_updatingUi = false;
    };
    fillOcrLanguages();
    connect(m_ocrCombo, &QComboBox::currentIndexChanged, this, fillOcrLanguages);

    m_translationCombo->clear();
    for (et::ITranslationProvider *provider : m_plugins.translationProviders())
        m_translationCombo->addItem(provider->displayName(), provider->id());

    m_exporterCombo->clear();
    for (et::ITextExporter *exporter : m_plugins.exporters())
        m_exporterCombo->addItem(exporter->displayName(), exporter->id());
    {
        QSettings saved;
        const int index = m_exporterCombo->findData(
            saved.value(QStringLiteral("export/provider")));
        if (index >= 0)
            m_exporterCombo->setCurrentIndex(index);
    }

    if (m_ocrCombo->count() == 0)
        m_ocrCombo->addItem(tr("Sin proveedor de OCR"), QString());
    if (m_translationCombo->count() == 0)
        m_translationCombo->addItem(tr("Sin proveedor de traducción"), QString());
    if (m_exporterCombo->count() == 0)
        m_exporterCombo->addItem(tr("Sin exportador"), QString());

    QSettings settings;
    const int savedProvider = m_translationCombo->findData(
        settings.value(QStringLiteral("translation/provider")));
    if (savedProvider >= 0)
        m_translationCombo->setCurrentIndex(savedProvider);
    connect(m_translationCombo, &QComboBox::currentIndexChanged, this, [this] {
        QSettings settings;
        settings.setValue(QStringLiteral("translation/provider"),
                          m_translationCombo->currentData());
    });
    refreshLanguageCombos();
}

void MainWindow::refreshLanguageCombos()
{
    const QString previousSource = m_sourceLangCombo->currentData().toString();
    const QString previousTarget = m_targetLangCombo->currentData().toString();

    QStringList languages;
    if (const auto *provider =
            m_plugins.translationProvider(m_translationCombo->currentData().toString())) {
        languages = provider->languages();
    }
    if (languages.isEmpty())
        languages = {QStringLiteral("auto"), QStringLiteral("en"), QStringLiteral("es")};

    m_updatingUi = true;
    m_sourceLangCombo->clear();
    m_targetLangCombo->clear();
    for (const QString &code : languages) {
        if (code == QLatin1String("auto")) {
            m_sourceLangCombo->addItem(languageDisplayName(code), code);
            continue;
        }
        m_sourceLangCombo->addItem(languageDisplayName(code), code);
        m_targetLangCombo->addItem(languageDisplayName(code), code);
    }
    if (m_sourceLangCombo->findData(QLatin1String("auto")) < 0)
        m_sourceLangCombo->insertItem(0, languageDisplayName(QStringLiteral("auto")),
                                      QStringLiteral("auto"));

    // Sin selección previa (arranque), se usa la guardada en Ajustes.
    QSettings savedLanguages;
    const QString wantedSource = previousSource.isEmpty()
        ? savedLanguages.value(QStringLiteral("translation/source"), QStringLiteral("auto")).toString()
        : previousSource;
    const QString wantedTarget = previousTarget.isEmpty()
        ? savedLanguages.value(QStringLiteral("translation/target"), QStringLiteral("es")).toString()
        : previousTarget;
    const int sourceIndex = m_sourceLangCombo->findData(wantedSource);
    m_sourceLangCombo->setCurrentIndex(sourceIndex >= 0 ? sourceIndex : 0);
    int targetIndex = m_targetLangCombo->findData(wantedTarget);
    if (targetIndex < 0)
        targetIndex = m_targetLangCombo->findData(QStringLiteral("es"));
    m_targetLangCombo->setCurrentIndex(targetIndex >= 0 ? targetIndex : 0);
    m_updatingUi = false;
}

int MainWindow::currentIndex() const
{
    return m_view ? m_view->selectedIndex() : -1;
}

void MainWindow::refreshBlockList(int selectIndex)
{
    m_updatingUi = true;
    m_blockList->clear();
    for (int i = 0; i < m_document.count(); ++i) {
        const et::TextBlock *block = m_document.blockAt(i);
        if (!block)
            continue;
        const QString label = tr("%1  %2  %3  %4")
                                  .arg(QString::number(i + 1, 10).rightJustified(2, QLatin1Char('0')),
                                       statusMark(block->status),
                                       tr("Escena %1").arg(block->scene),
                                       shortText(block->text, 70));
        auto *item = new QListWidgetItem(label, m_blockList);
        // El texto completo y su traducción, al pasar el ratón: la fila no
        // corta nada importante.
        QString tip = block->text;
        if (block->hasTranslation())
            tip += QStringLiteral("\n\n") + block->translation;
        if (!tip.isEmpty())
            item->setToolTip(tip);
    }
    if (selectIndex >= 0 && selectIndex < m_blockList->count())
        m_blockList->setCurrentRow(selectIndex);
    m_updatingUi = false;
}

void MainWindow::updateBlockGeometryLabel()
{
    const int index = currentIndex();
    const et::TextBlock *block = m_document.blockAt(index);
    if (!block) {
        m_coordsLabel->setText(tr("Sin bloque seleccionado"));
        return;
    }
    QStringList info;
    info.append(tr("Bloque %1 de %2").arg(index + 1).arg(m_document.count()));
    info.append(tr("X %1 · Y %2 · %3 × %4 px")
                    .arg(qRound(block->rect.x()))
                    .arg(qRound(block->rect.y()))
                    .arg(qRound(block->rect.width()))
                    .arg(qRound(block->rect.height())));
    if (block->confidence >= 0.0)
        info.append(tr("Confianza %1%").arg(qRound(block->confidence * 100.0)));
    if (!block->engine.isEmpty())
        info.append(tr("Motor: %1").arg(block->engine));
    // Título y datos en una sola línea: a 620 px ese alto es para el texto.
    m_coordsLabel->setText(QStringLiteral("<b style=\"font-size: 10pt\">%1</b>"
                                          "<span style=\"color: #5b6475\"> · %2</span>")
                               .arg(info.first().toHtmlEscaped(),
                                    info.mid(1).join(QStringLiteral(" · ")).toHtmlEscaped()));
}

void MainWindow::refreshBlockDetails()
{
    const int index = currentIndex();
    const et::TextBlock *block = m_document.blockAt(index);

    m_updatingUi = true;
    clearFontPreviewRows();
    const bool enabled = block != nullptr;
    m_originalEdit->setEnabled(enabled);
    m_translationEdit->setEnabled(enabled);
    if (m_angleSpin) {
        m_angleSpin->setEnabled(enabled);
        m_angleSpin->setValue(block ? et::orientedBox(block->rect, block->polygon).angle : 0.0);
    }
    if (m_sceneSpin) {
        m_sceneSpin->setEnabled(enabled);
        m_sceneSpin->setRange(1, qMax(99, m_document.maxScene() + 1));
        m_sceneSpin->setValue(block ? block->scene : 1);
    }

    if (!block) {
        m_originalEdit->clear();
        m_translationEdit->clear();
        updateBlockGeometryLabel();
        m_fontsLabel->setText(tr("Sin sugerencias todavía."));
        if (m_alternativesList)
            m_alternativesList->clear();
        if (m_alternativesBox)
            m_alternativesBox->hide();
    } else {
        if (m_originalEdit->toPlainText() != block->text)
            m_originalEdit->setPlainText(block->text);
        if (m_translationEdit->toPlainText() != block->translation)
            m_translationEdit->setPlainText(block->translation);
        if (m_alternativesList && m_alternativesBox) {
            m_alternativesList->clear();
            QStringList shown;
            for (const QString &alternative : block->alternatives) {
                const QString trimmed = alternative.trimmed();
                if (trimmed.isEmpty() || trimmed == block->text.trimmed() || shown.contains(trimmed))
                    continue;
                shown.append(trimmed);
                auto *item = new QListWidgetItem(trimmed, m_alternativesList);
                item->setData(Qt::UserRole, trimmed);
                item->setToolTip(trimmed);
            }
            if (!shown.isEmpty()) {
                const int sampleRow = m_alternativesList->sizeHintForRow(0);
                const int rowHeight = sampleRow > 0 ? sampleRow : 22;
                m_alternativesList->setFixedHeight(qMin(3, shown.size()) * rowHeight
                                                   + 2 * m_alternativesList->frameWidth() + 4);
            }
            m_alternativesBox->setVisible(!shown.isEmpty());
        }

        updateBlockGeometryLabel();

        if (block->fonts.isEmpty()) {
            m_fontsLabel->setText(tr("Sin sugerencias todavía."));
        } else {
            // 60 % ya es una muestra útil para probar en el texto, aunque no
            // llegue al 75 % que se exige para llamarla coincidencia sostenida.
            const bool firstUsable = block->fonts.first().score >= 0.60;
            QString heading = firstUsable
                ? tr("Ordenadas por parecido de forma, no es una identificación exacta.")
                : tr("Ninguna se parece lo suficiente; este es el conjunto más cercano.");
            const int limit = et::fontResultLimit();
            const int shown = qMin(static_cast<int>(block->fonts.size()), limit);
            if (block->fonts.size() > shown) {
                heading += QLatin1Char(' ')
                    + tr("Se muestran los %1 mejores de %2; aumenta la cantidad en Ajustes → Tipografías.")
                          .arg(shown)
                          .arg(block->fonts.size());
            }
            m_fontsLabel->setText(heading);

            const QImage image = m_document.image();
            const QImage original = et::cropBlockRegion(image, block->rect, block->polygon, 0);
            const bool mixedReliability = firstUsable;
            if (!original.isNull()) {
                QImage scaled = original;
                if (scaled.width() > 165)
                    scaled = scaled.scaledToWidth(165, Qt::SmoothTransformation);
                if (scaled.height() > 130)
                    scaled = scaled.scaledToHeight(130, Qt::SmoothTransformation);
                addFontPreviewRow(tr("Original del cómic"), QString(), scaled, QString(), QString());
            }
            for (int index = 0; index < shown; ++index) {
                const et::FontCandidate &candidate = block->fonts.at(index);
                const int rank = index + 1;
                const QString family = candidate.family.section(QStringLiteral(" — "), 0, 0);
                const QString style = candidate.family.section(QStringLiteral(" — "), 1);
                QString detail = tr("%1 · %2 %").arg(style).arg(qRound(candidate.score * 100.0));
                if (mixedReliability && candidate.score < 0.60)
                    detail += tr(" · no confirmada");
                addFontPreviewRow(tr("%1. %2").arg(rank).arg(family), detail,
                                  renderFontSample(family, style, block->text.simplified(), 165),
                                  candidate.sourceUrl, candidate.licenseNote);
            }
        }
    }
    m_updatingUi = false;
}

void MainWindow::clearFontPreviewRows()
{
    m_fontRows.clear();
    if (!m_fontListLayout)
        return;
    // Sin candidatas la lista no ocupa sitio: el panel solo enseña el botón.
    if (m_fontScroll)
        m_fontScroll->setVisible(false);
    while (QLayoutItem *item = m_fontListLayout->takeAt(0)) {
        if (QWidget *widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
}

void MainWindow::addFontPreviewRow(const QString &title, const QString &detail,
                                   const QImage &sample, const QString &sourceUrl,
                                   const QString &licenseNote)
{
    if (!m_fontListLayout)
        return;
    // Nombre a la izquierda y muestra a la derecha: así caben muchas filas en
    // la lista y se pueden comparar varias tipografías sin desplazarse. La
    // altura es fija para que ninguna fila quede cortada por el borde.
    // La licencia visible: DaFont no es apto para uso comercial sin revisar.
    const bool isDaFont = licenseNote.contains(QStringLiteral("DaFont"));
    m_fontRows << title + QStringLiteral(" | ") + detail
                  + (licenseNote.isEmpty() ? QString() : QStringLiteral(" | ") + licenseNote);

    // La altura la fija el contenido: el nombre cabe en una línea con puntos
    // suspensivos y la nota de licencia pasa a una segunda línea. Antes una
    // altura fija recortaba las notas largas.
    auto *row = new QWidget(m_fontList);
    row->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(2, 5, 2, 5);
    layout->setSpacing(8);

    auto *labels = new QVBoxLayout();
    labels->setContentsMargins(0, 0, 0, 0);
    labels->setSpacing(2);
    auto *titleLabel = new QLabel(row);
    titleLabel->setFixedWidth(145);
    titleLabel->setWordWrap(false);
    titleLabel->setAlignment(Qt::AlignLeft | Qt::AlignBottom);
    titleLabel->setTextFormat(Qt::RichText);
    titleLabel->setOpenExternalLinks(true);
    const QString shortTitle =
        QFontMetrics(titleLabel->font()).elidedText(title, Qt::ElideRight, 139);
    titleLabel->setToolTip(title);
    titleLabel->setText(sourceUrl.isEmpty()
                            ? shortTitle.toHtmlEscaped()
                            : QStringLiteral("<a href=\"%1\">%2</a>")
                                  .arg(sourceUrl.toHtmlEscaped(), shortTitle.toHtmlEscaped()));
    labels->addWidget(titleLabel);

    QString detailHtml = detail.toHtmlEscaped();
    if (!licenseNote.isEmpty()) {
        detailHtml += QStringLiteral("<br><span style=\"color: %1; %2\">%3</span>")
                          .arg(isDaFont ? QStringLiteral("#8b1d1d") : QStringLiteral("#7c8494"),
                               isDaFont ? QStringLiteral("font-weight: 600;") : QString(),
                               licenseNote.toHtmlEscaped());
    }
    if (!detailHtml.isEmpty()) {
        auto *detailLabel = new QLabel(row);
        detailLabel->setFixedWidth(145);
        detailLabel->setWordWrap(true);
        detailLabel->setTextFormat(Qt::RichText);
        detailLabel->setStyleSheet(QStringLiteral("color: #5b6475; font-size: 9pt;"));
        detailLabel->setText(detailHtml);
        if (!licenseNote.isEmpty())
            detailLabel->setToolTip(licenseNote);
        labels->addWidget(detailLabel);
    }
    layout->addLayout(labels);

    auto *sampleLabel = new QLabel(row);
    sampleLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    sampleLabel->setMinimumWidth(0);
    if (sample.isNull()) {
        sampleLabel->setText(tr("Sin muestra"));
    } else {
        sampleLabel->setPixmap(QPixmap::fromImage(sample));
    }
    layout->addWidget(sampleLabel, 1);

    m_fontListLayout->addWidget(row);
    if (m_fontScroll)
        m_fontScroll->setVisible(true);
}

void MainWindow::updateWindowTitle()
{
    QString title = tr("Koma");
    if (m_document.hasImage()) {
        title += QStringLiteral(" — ") + m_document.imageFileName();
        if (!m_document.projectPath().isEmpty())
            title += QStringLiteral(" [") + QFileInfo(m_document.projectPath()).fileName() + QStringLiteral("]");
    }
    if (m_document.isDirty())
        title += QStringLiteral(" *");
    setWindowTitle(title);
}

void MainWindow::applyDocumentChanged()
{
    updateWindowTitle();
    m_view->update();
    refreshBlockDetails();
}

bool MainWindow::TaskControl::reportProgress(const QString &stage, int step, int total)
{
    if (m_cancelled.load())
        return false;
    QMetaObject::invokeMethod(
        m_window,
        [window = m_window, stage, step, total]() {
            window->handleTaskProgress(stage, step, total);
        },
        Qt::QueuedConnection);
    return true;
}

void MainWindow::handleTaskProgress(const QString &stage, int step, int total)
{
    if (!m_busy)
        return;
    if (total > 0) {
        m_progress->setRange(0, total);
        m_progress->setValue(std::min(step, total));
        statusBar()->showMessage(tr("%1: %2 de %3").arg(stage).arg(step).arg(total));
    } else {
        m_progress->setRange(0, 0);
        statusBar()->showMessage(stage);
    }
}

void MainWindow::cancelCurrentWork()
{
    if (!m_busy || !m_taskControl)
        return;
    m_taskControl->requestCancel();
    m_cancelButton->setEnabled(false);
    statusBar()->showMessage(tr("Cancelando en la siguiente etapa segura…"));
}

void MainWindow::setBusy(bool busy, const QString &message)
{
    m_busy = busy;
    m_progress->setVisible(busy);
    if (busy)
        m_progress->setRange(0, 0);
    m_cancelButton->setEnabled(busy);
    m_view->setEnabled(!busy);
    m_blockList->setEnabled(!busy);
    m_originalEdit->setEnabled(!busy && currentIndex() >= 0);
    m_translationEdit->setEnabled(!busy && currentIndex() >= 0);
    if (busy && !message.isEmpty())
        statusBar()->showMessage(message);
    if (!busy)
        m_taskControl.reset();
}

void MainWindow::toggleFontsPanel(bool visible)
{
    QWidget *panel = findChild<QWidget *>(QStringLiteral("fontsPanel"));
    if (!panel)
        return;
    if (panel->isVisible() == visible) {
        if (visible)
            suggestFonts();
        return;
    }
    panel->setVisible(visible);
    if (visible) {
        if (auto *splitter = findChild<QSplitter *>(QStringLiteral("leftSplitter")))
            splitter->setSizes({160, 360});
        suggestFonts();
    }
}

void MainWindow::checkBlock(int index)
{
    if (!m_document.blockAt(index))
        return;
    m_view->setSelectedIndex(index);
    if (index < m_blockList->count())
        m_blockList->setCurrentRow(index);
    refreshBlockDetails();
    suggestFonts();
}

bool MainWindow::scanNow()
{
    runDetection();
    QElapsedTimer timer;
    timer.start();
    while (m_busy && timer.elapsed() < 600000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    for (int pass = 0; pass < 5; ++pass)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    return !m_busy;
}

bool MainWindow::splitBlockNow(int index)
{
    if (!m_document.blockAt(index))
        return false;
    m_view->setSelectedIndex(index);
    if (index < m_blockList->count())
        m_blockList->setCurrentRow(index);
    refreshBlockDetails();
    splitSelectedBlock();
    QElapsedTimer timer;
    timer.start();
    while (m_busy && timer.elapsed() < 600000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    for (int pass = 0; pass < 5; ++pass)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    return !m_busy;
}

QStringList MainWindow::blockDump() const
{
    QStringList lines;
    const QVector<et::TextBlock> &blocks = m_document.blocks();
    for (int i = 0; i < blocks.size(); ++i) {
        const et::TextBlock &block = blocks.at(i);
        QStringList points;
        points.reserve(block.polygon.size());
        for (const QPointF &point : block.polygon)
            points.append(QStringLiteral("%1,%2")
                              .arg(point.x(), 0, 'f', 1)
                              .arg(point.y(), 0, 'f', 1));
        lines.append(QStringLiteral("%1|%2,%3,%4,%5|%6|%7")
                         .arg(i + 1)
                         .arg(block.rect.x(), 0, 'f', 1)
                         .arg(block.rect.y(), 0, 'f', 1)
                         .arg(block.rect.width(), 0, 'f', 1)
                         .arg(block.rect.height(), 0, 'f', 1)
                         .arg(points.join(QLatin1Char(' ')))
                         .arg(block.text));
    }
    return lines;
}

bool MainWindow::saveViewShot(const QString &path)
{
    return m_view->grab().save(path);
}

void MainWindow::openPath(const QString &path)
{
    const QFileInfo info(path);
    if (info.suffix().compare(QLatin1String("json"), Qt::CaseInsensitive) == 0) {
        QString error;
        if (!m_document.openProject(path, &error)) {
            QMessageBox::warning(this, tr("No se pudo abrir el proyecto"), error);
            return;
        }
        // Si el proyecto usa un idioma que el proveedor activo no anuncia, se
        // muestra igualmente en lugar de cambiarlo en silencio.
        auto selectLanguage = [](QComboBox *combo, const QString &code) {
            if (code.isEmpty())
                return;
            int index = combo->findData(code);
            if (index < 0) {
                combo->insertItem(0, languageDisplayName(code), code);
                index = 0;
            }
            combo->setCurrentIndex(index);
        };
        selectLanguage(m_sourceLangCombo, m_document.sourceLanguage());
        selectLanguage(m_targetLangCombo, m_document.targetLanguage());
        rememberDirectory(path);
    } else {
        QString error;
        if (!m_document.loadImage(path, &error)) {
            QMessageBox::warning(this, tr("No se pudo abrir la imagen"), error);
            return;
        }
        rememberDirectory(path);
    }

    m_view->setDocument(&m_document);
    refreshBlockList();
    refreshBlockDetails();
    updateWindowTitle();
    statusBar()->showMessage(tr("Imagen cargada: %1").arg(m_document.imageFileName()), 4000);
}

void MainWindow::openImage()
{
    if (!maybeSave())
        return;
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Abrir imagen"), lastDirectory(),
        tr("Imágenes (*.png *.jpg *.jpeg *.webp *.bmp *.gif)"));
    if (path.isEmpty())
        return;
    openPath(path);
}

void MainWindow::openProject()
{
    if (!maybeSave())
        return;
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Abrir proyecto"), lastDirectory(), tr("Proyecto Koma (*.json)"));
    if (path.isEmpty())
        return;
    openPath(path);
}

bool MainWindow::saveProject()
{
    if (!m_document.hasImage()) {
        statusBar()->showMessage(tr("No hay ninguna imagen abierta."), 4000);
        return false;
    }
    if (m_document.projectPath().isEmpty())
        return saveProjectAs();

    QString error;
    if (!m_document.saveProject(m_document.projectPath(), &error)) {
        QMessageBox::warning(this, tr("No se pudo guardar"), error);
        return false;
    }
    updateWindowTitle();
    statusBar()->showMessage(tr("Proyecto guardado."), 4000);
    return true;
}

bool MainWindow::saveProjectAs()
{
    if (!m_document.hasImage()) {
        statusBar()->showMessage(tr("No hay ninguna imagen abierta."), 4000);
        return false;
    }
    const QString suggested =
        QFileInfo(m_document.imagePath()).absolutePath() + QLatin1Char('/')
        + QFileInfo(m_document.imagePath()).completeBaseName() + QStringLiteral(".koma.json");
    const QString path = QFileDialog::getSaveFileName(this, tr("Guardar proyecto"), suggested,
                                                      tr("Proyecto Koma (*.json)"));
    if (path.isEmpty())
        return false;

    QString error;
    if (!m_document.saveProject(path, &error)) {
        QMessageBox::warning(this, tr("No se pudo guardar"), error);
        return false;
    }
    rememberDirectory(path);
    updateWindowTitle();
    statusBar()->showMessage(tr("Proyecto guardado."), 4000);
    return true;
}

bool MainWindow::maybeSave()
{
    if (!m_document.isDirty() || !m_document.hasImage())
        return true;
    const auto answer = QMessageBox::question(
        this, tr("Cambios sin guardar"),
        tr("El proyecto tiene cambios sin guardar. ¿Quieres guardarlos?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Save)
        return saveProject();
    return answer == QMessageBox::Discard;
}

void MainWindow::onLanguagesChanged()
{
    if (m_updatingUi)
        return;
    m_document.setSourceLanguage(m_sourceLangCombo->currentData().toString());
    m_document.setTargetLanguage(m_targetLangCombo->currentData().toString());
    updateWindowTitle();
}

void MainWindow::onBlockSelected(int index)
{
    if (m_updatingUi)
        return;
    m_updatingUi = true;
    if (index >= 0 && index < m_blockList->count())
        m_blockList->setCurrentRow(index);
    else
        m_blockList->setCurrentRow(-1);
    m_updatingUi = false;
    refreshBlockDetails();
}

void MainWindow::onBlockListSelectionChanged()
{
    if (m_updatingUi)
        return;
    const int row = m_blockList->currentRow();
    m_updatingUi = true;
    m_view->setSelectedIndex(row);
    m_updatingUi = false;
    refreshBlockDetails();
}

void MainWindow::onBlockGeometryChanged(int index)
{
    if (index < 0)
        return;
    refreshBlockDetails();
    const et::TextBlock *block = m_document.blockAt(index);
    if (block) {
        const et::OrientedBox frame = et::orientedBox(block->rect, block->polygon);
        statusBar()->showMessage(tr("Bloque %1: X %2 · Y %3 · %4 × %5 px · %6° · Leer "
                                    "(Ctrl+Shift+R) lo vuelve a leer")
                                     .arg(index + 1)
                                     .arg(qRound(block->rect.x()))
                                     .arg(qRound(block->rect.y()))
                                     .arg(qRound(block->rect.width()))
                                     .arg(qRound(block->rect.height()))
                                     .arg(frame.angle, 0, 'f', 1),
                                 3000);
    }
    updateWindowTitle();
}

void MainWindow::onBlockAngleChanged(double angle)
{
    if (m_updatingUi)
        return;
    const int index = currentIndex();
    et::TextBlock *block = m_document.blockAt(index);
    if (!block)
        return;
    const et::OrientedBox frame = et::orientedBox(block->rect, block->polygon);
    if (std::abs(frame.angle - angle) < 0.049)
        return;
    m_document.setBlockAngle(index, angle, true);
    updateBlockGeometryLabel();
    m_view->update();
    updateWindowTitle();
    statusBar()->showMessage(tr("Bloque %1 girado a %2°. El OCR leerá la zona enderezada.")
                                 .arg(index + 1)
                                 .arg(angle, 0, 'f', 1),
                             4000);
}

void MainWindow::beginAddRegion()
{
    if (!m_document.hasImage()) {
        statusBar()->showMessage(tr("Abre una imagen antes de añadir regiones."), 4000);
        return;
    }
    m_view->setDrawMode(true);
    statusBar()->showMessage(tr("Arrastra sobre la imagen para crear una región."));
}

void MainWindow::onRegionCreated(const QRectF &imageRect)
{
    // La región manual hereda la escena del bloque seleccionado: si se está
    // trabajando en una escena concreta, no cae en la escena 1 por defecto.
    const et::TextBlock *selectedBlock = m_document.blockAt(currentIndex());
    const int scene = selectedBlock ? selectedBlock->scene : 1;
    const int index = m_document.addBlock(imageRect);
    m_document.setBlockScene(index, scene);
    refreshBlockList(index);
    m_view->setSelectedIndex(index);
    refreshBlockDetails();
    updateWindowTitle();

    const et::TextBlock *block = m_document.blockAt(index);
    if (!block) {
        statusBar()->showMessage(tr("Región añadida. Escribe su transcripción."), 4000);
        m_originalEdit->setFocus();
        return;
    }
    // La región nueva se lee con el OCR elegido: el usuario solo corrige.
    readRegionText(block->id);
}

void MainWindow::readRegionText(const QString &blockId, bool replace)
{
    et::IOcrProvider *provider = m_plugins.ocrProvider(m_ocrCombo->currentData().toString());
    const int index = m_document.indexOfBlockId(blockId);
    const et::TextBlock *block = m_document.blockAt(index);
    // Margen corto: el motor necesita unos píxeles libres alrededor del texto.
    const QImage crop = block
        ? et::cropBlockRegion(m_document.image(), block->rect, block->polygon, 4)
        : QImage();
    if (m_busy || !provider || crop.width() < 8 || crop.height() < 8) {
        statusBar()->showMessage(tr("Región añadida. Escribe su transcripción."), 5000);
        m_originalEdit->setFocus();
        return;
    }

    et::OcrRequest request;
    request.image = crop;
    request.language = ocrLanguage();
    request.alternatives = ocrAlternatives();
    auto control = std::make_shared<TaskControl>(this);
    m_taskControl = control;
    request.control = control.get();

    setBusy(true, tr("Leyendo la región…"));
    std::thread([this, provider, request, blockId, replace, control]() {
        const et::OcrResponse response = provider->detect(request);
        QMetaObject::invokeMethod(
            this,
            [this, response, blockId, replace]() { handleRegionText(response, blockId, replace); },
            Qt::QueuedConnection);
    }).detach();
}

void MainWindow::rereadSelectedBlock()
{
    if (m_busy) {
        statusBar()->showMessage(tr("Espera a que termine el trabajo en curso."), 4000);
        return;
    }
    const int index = currentIndex();
    const et::TextBlock *block = m_document.blockAt(index);
    if (!block) {
        statusBar()->showMessage(tr("Selecciona un bloque para leerlo."), 4000);
        return;
    }
    const QString blockId = block->id;
    const bool written = block->textEdited;

    if (written) {
        const auto answer = QMessageBox::question(
            this, tr("Leer región con OCR"),
            tr("La lectura sustituye el texto que escribiste en el bloque %1.\n¿Continuar?")
                .arg(index + 1),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
    }
    readRegionText(blockId, true);
}

QString MainWindow::ocrLanguage() const
{
    if (!m_ocrLangCombo)
        return QStringLiteral("auto");
    const QString language = m_ocrLangCombo->currentData().toString();
    return language.isEmpty() ? QStringLiteral("auto") : language;
}

int MainWindow::ocrAlternatives() const
{
    return qBound(1, QSettings().value(QStringLiteral("ocr/alternatives"), 1).toInt(), 3);
}

void MainWindow::readBlockForShot(int index)
{
    if (index >= 0 && m_blockList && index < m_blockList->count())
        m_blockList->setCurrentRow(index);
    // Misma acción que el botón «Leer»: OCR real y el mismo manejador.
    rereadSelectedBlock();
}

void MainWindow::translateSelectedForShot()
{
    translateSelected();
}

void MainWindow::splitSelectedBlock()
{
    if (m_busy) {
        statusBar()->showMessage(tr("Espera a que termine el trabajo en curso."), 4000);
        return;
    }
    const et::TextBlock *block = m_document.blockAt(currentIndex());
    if (!block) {
        statusBar()->showMessage(tr("Selecciona un bloque para separarlo."), 4000);
        return;
    }
    et::IOcrProvider *provider = m_plugins.ocrProvider(m_ocrCombo->currentData().toString());
    const QImage image = m_document.image();
    const et::OrientedBox frame = et::orientedBox(block->rect, block->polygon);
    const bool tilted = std::abs(frame.angle) >= 0.05;
    // Sin margen extra: así el recorte coincide con el que usó el escaneo y las
    // líneas se leen con el mismo texto. Si el bloque está ladeado se endereza
    // antes del OCR y luego se devuelve cada línea a los ejes de la página.
    QImage splitImage;
    QTransform back;
    if (tilted) {
        splitImage = et::cropBlockRegion(image, block->rect, block->polygon, 0);
        back = et::deskewedToImageTransform(splitImage, frame);
    } else {
        const QRect area = block->rect.normalized().toAlignedRect().intersected(image.rect());
        splitImage = image.copy(area);
        back = QTransform::fromTranslate(area.x(), area.y());
    }
    if (!provider || splitImage.width() < 8 || splitImage.height() < 8) {
        statusBar()->showMessage(tr("La zona del bloque es demasiado pequeña."), 4000);
        return;
    }

    const QString blockId = block->id;
    et::OcrRequest request;
    request.image = splitImage;
    request.language = ocrLanguage();
    request.alternatives = ocrAlternatives();
    auto control = std::make_shared<TaskControl>(this);
    m_taskControl = control;
    request.control = control.get();

    setBusy(true, tr("Separando el bloque en líneas…"));
    std::thread([this, provider, request, blockId, back, tilted, control]() {
        et::OcrResponse response = provider->detect(request);
        for (et::DetectedRegion &region : response.regions) {
            const QRectF r = region.rect.normalized();
            region.rect = back.mapRect(r);
            if (tilted) {
                // Las líneas salen horizontales del recorte enderezado: al
                // volver a la página, cada esquina recupera la inclinación del
                // bloque como un cuadrilátero de cuatro puntos.
                QPolygonF quad;
                quad << back.map(r.topLeft()) << back.map(r.topRight())
                     << back.map(r.bottomRight()) << back.map(r.bottomLeft());
                region.polygon = quad;
            } else if (!region.polygon.isEmpty()) {
                // El polígono viaja con el rectángulo: sin esto el bloque
                // separado queda en coordenadas del recorte y no de la página.
                region.polygon = back.map(region.polygon);
            }
        }
        QMetaObject::invokeMethod(
            this, [this, response, blockId]() { handleSplitBlock(response, blockId); },
            Qt::QueuedConnection);
    }).detach();
}

void MainWindow::handleSplitBlock(const et::OcrResponse &response, const QString &blockId)
{
    setBusy(false);
    const int index = m_document.indexOfBlockId(blockId);
    if (index < 0)
        return;

    QStringList texts;
    for (const et::DetectedRegion &region : response.regions) {
        if (!region.text.trimmed().isEmpty())
            texts.append(region.text.trimmed());
    }
    if (!response.ok || texts.size() < 2) {
        statusBar()->showMessage(tr("No se encontraron varias líneas en el bloque."), 6000);
        return;
    }

    // Las líneas separadas siguen en la misma escena que el bloque original.
    const int scene = m_document.blockAt(index) ? m_document.blockAt(index)->scene : 1;
    m_document.removeBlock(index);
    const int before = m_document.count();
    const int added = m_document.applyDetectedRegions(response.regions, response.engine);
    for (int i = before; i < m_document.count(); ++i)
        m_document.setBlockScene(i, scene);
    m_document.sortBlocksInReadingOrder();
    refreshBlockList();
    m_view->setSelectedIndex(-1);
    refreshBlockDetails();
    updateWindowTitle();
    statusBar()->showMessage(tr("Bloque separado en %n línea(s).", "", added), 6000);
}

void MainWindow::handleRegionText(const et::OcrResponse &response, const QString &blockId,
                                  bool replace)
{
    setBusy(false);
    const int index = m_document.indexOfBlockId(blockId);
    if (index < 0)
        return; // La región se borró mientras se leía.
    et::TextBlock *block = m_document.blockAt(index);
    if (!block)
        return;

    if (response.cancelled) {
        statusBar()->showMessage(tr("Lectura de la región cancelada. Escríbela si hace falta."), 6000);
        m_originalEdit->setFocus();
        return;
    }

    QStringList lines;
    QVector<QStringList> partOptions;
    bool allVertical = !response.regions.isEmpty();
    for (const et::DetectedRegion &region : response.regions) {
        const QString text = region.text.trimmed();
        if (text.isEmpty())
            continue;
        lines.append(text);
        partOptions.append(region.alternatives);
        allVertical = allVertical && region.vertical;
    }
    if (!response.ok || lines.isEmpty()) {
        statusBar()->showMessage(response.error.isEmpty()
                                     ? tr("No se encontró texto en la región. Escríbelo.")
                                     : response.error,
                                 7000);
        m_originalEdit->setFocus();
        return;
    }
    // Si el usuario escribió mientras se leía, su texto manda, salvo que haya
    // pedido volver a leer el bloque.
    if (!replace && (!block->text.trimmed().isEmpty() || block->textEdited)) {
        statusBar()->showMessage(tr("Texto leído en la región, pero conservaste el tuyo."), 6000);
        return;
    }

    const QString text = lines.join(QLatin1Char(' '));
    // Alternativas de la línea completa: se cambia un trozo (a menudo el
    // detector parte la línea en dos) y se conservan los demás.
    QStringList alternatives;
    const int wanted = qBound(1, ocrAlternatives(), 3) - 1;
    for (int part = 0; part < lines.size() && alternatives.size() < wanted; ++part) {
        for (const QString &alternative : partOptions.at(part)) {
            if (alternatives.size() >= wanted)
                break;
            QStringList combined = lines;
            combined[part] = alternative.trimmed();
            const QString joined = combined.join(QLatin1Char(' '));
            if (joined == text || alternatives.contains(joined))
                continue;
            alternatives.append(joined);
        }
    }
    block->ocrText = text;
    block->alternatives = alternatives;
    block->engine = response.engine;
    block->vertical = allVertical;
    block->textEdited = false;
    m_document.setBlockText(index, text, false);
    refreshBlockList(index);
    refreshBlockDetails();
    updateWindowTitle();
    statusBar()->showMessage(
        tr("Región leída: %n carácter(es). Revisa la transcripción.", "", text.size()), 7000);
    m_originalEdit->setFocus();
}

void MainWindow::removeSelectedBlock()
{
    const int index = currentIndex();
    if (index < 0) {
        statusBar()->showMessage(tr("Selecciona un bloque para eliminarlo."), 3000);
        return;
    }
    m_document.removeBlock(index);
    const int next = qMin(index, m_document.count() - 1);
    refreshBlockList(next);
    m_view->setSelectedIndex(next);
    refreshBlockDetails();
    updateWindowTitle();
}

void MainWindow::moveBlockUp()
{
    moveSelectedBlock(-1);
}

void MainWindow::moveBlockDown()
{
    moveSelectedBlock(1);
}

void MainWindow::moveSelectedBlock(int delta)
{
    const int index = currentIndex();
    if (index < 0) {
        statusBar()->showMessage(tr("Selecciona un bloque para cambiar su orden."), 3000);
        return;
    }
    const int target = index + delta;
    if (!m_document.moveBlock(index, target)) {
        statusBar()->showMessage(delta < 0 ? tr("El bloque ya es el primero.")
                                          : tr("El bloque ya es el último."),
                                 3000);
        return;
    }
    refreshBlockList(target);
    m_view->setSelectedIndex(target);
    refreshBlockDetails();
    updateWindowTitle();
    statusBar()->showMessage(tr("Bloque %1 movido a la posición %2.")
                                 .arg(index + 1)
                                 .arg(target + 1),
                             4000);
}

void MainWindow::toggleReviewed()
{
    const int index = currentIndex();
    et::TextBlock *block = m_document.blockAt(index);
    if (!block)
        return;
    const et::BlockStatus next =
        block->status == et::BlockStatus::Reviewed ? et::BlockStatus::Pending : et::BlockStatus::Reviewed;
    m_document.setBlockStatus(index, next);
    refreshBlockList(index);
    refreshBlockDetails();
    updateWindowTitle();
}

void MainWindow::newSceneForSelectedBlock()
{
    const int index = currentIndex();
    if (!m_document.blockAt(index)) {
        statusBar()->showMessage(tr("Selecciona un bloque para asignarle una escena."), 3000);
        return;
    }
    const int scene = m_document.maxScene() + 1;
    m_document.setBlockScene(index, scene);
    refreshBlockList(index);
    refreshBlockDetails();
    updateWindowTitle();
    statusBar()->showMessage(
        tr("Bloque %1 en la escena %2. Los bloques de la misma escena se traducen juntos.")
            .arg(index + 1)
            .arg(scene),
        5000);
}

void MainWindow::onBlockSceneChanged(int scene)
{
    if (m_updatingUi)
        return;
    const int index = currentIndex();
    const et::TextBlock *block = m_document.blockAt(index);
    if (!block || block->scene == scene)
        return;
    m_document.setBlockScene(index, scene);
    refreshBlockList(index);
    updateWindowTitle();
    statusBar()->showMessage(tr("Bloque %1 en la escena %2.").arg(index + 1).arg(scene), 4000);
}

void MainWindow::onOriginalEdited()
{
    if (m_updatingUi)
        return;
    const int index = currentIndex();
    if (index < 0)
        return;
    m_document.setBlockText(index, m_originalEdit->toPlainText(), true);
    const et::TextBlock *block = m_document.blockAt(index);
    if (block && m_translationEdit->toPlainText() != block->translation) {
        m_updatingUi = true;
        m_translationEdit->setPlainText(block->translation);
        m_updatingUi = false;
    }
    refreshBlockList(index);
    updateWindowTitle();
    m_view->update();
}

void MainWindow::onTranslationEdited()
{
    if (m_updatingUi)
        return;
    const int index = currentIndex();
    if (index < 0)
        return;
    m_document.setBlockTranslation(index, m_translationEdit->toPlainText(), true);
    refreshBlockList(index);
    updateWindowTitle();
}

QVariantMap MainWindow::translationConfig(et::ITranslationProvider *provider) const
{
    // Los motores sin clave (Google, DeepL, Edge) usan su propio endpoint: la
    // dirección de Ajustes solo se envía a los que la declaran (LibreTranslate).
    if (!provider || !provider->defaultConfig().contains(QStringLiteral("endpoint")))
        return {};

    QSettings settings;
    QVariantMap config;
    config.insert(QStringLiteral("endpoint"),
                  settings.value(QStringLiteral("translation/endpoint"),
                                 QStringLiteral("http://localhost:5000")).toString());
    config.insert(QStringLiteral("apiKey"),
                  et::secure::loadSecret(QStringLiteral("translation/apiKey")));
    return config;
}

void MainWindow::runDetection()
{
    if (m_busy)
        return;
    if (!m_document.hasImage()) {
        statusBar()->showMessage(tr("Abre una imagen antes de detectar texto."), 4000);
        return;
    }
    et::IOcrProvider *provider = m_plugins.ocrProvider(m_ocrCombo->currentData().toString());
    if (!provider) {
        QMessageBox::warning(this, tr("Sin OCR"),
                             tr("No hay ningún proveedor de OCR cargado. Comprueba la carpeta de plugins."));
        return;
    }

    auto control = std::make_shared<TaskControl>(this);
    m_taskControl = control;
    et::OcrRequest request;
    request.image = m_document.image();
    request.language = ocrLanguage();
    request.alternatives = ocrAlternatives();
    request.control = control.get();
    const QString providerId = provider->id();

    setBusy(true, tr("Detectando regiones de texto…"));
    std::thread([this, provider, request, providerId, control]() {
        const et::OcrResponse response = provider->detect(request);
        QMetaObject::invokeMethod(
            this, [this, response, providerId]() { handleDetection(response, providerId); },
            Qt::QueuedConnection);
    }).detach();
}

void MainWindow::handleDetection(const et::OcrResponse &response, const QString &engine)
{
    setBusy(false);
    if (response.cancelled) {
        statusBar()->showMessage(tr("Detección cancelada. El documento no se modificó."), 6000);
        return;
    }
    if (!response.ok) {
        QMessageBox::warning(this, tr("No se pudo detectar texto"), response.error);
        statusBar()->showMessage(tr("Detección fallida."), 6000);
        return;
    }

    // Las líneas del mismo globo se unen en un bloque: así el globo se rellena
    // y se traduce de una vez. El usuario puede separarlo si no le sirve.
    const QVector<et::DetectedRegion> grouped = et::groupLinesIntoBlocks(response.regions);
    const int added = m_document.applyDetectedRegions(grouped, engine);
    m_document.sortBlocksInReadingOrder();
    refreshBlockList();
    m_view->setSelectedIndex(-1);
    refreshBlockDetails();
    updateWindowTitle();

    QString message = tr("%1 regiones, %2 bloques nuevos. Revisa y transcribe.")
                          .arg(grouped.size())
                          .arg(added);
    if (!response.warnings.isEmpty())
        message += QStringLiteral(" ") + response.warnings.first();
    statusBar()->showMessage(message, 8000);
}

void MainWindow::translateAll()
{
    startTranslation(false);
}

void MainWindow::translateSelected()
{
    startTranslation(true);
}

void MainWindow::startTranslation(bool onlySelected)
{
    if (m_busy)
        return;
    if (!m_document.hasImage()) {
        statusBar()->showMessage(tr("Abre una imagen antes de traducir."), 4000);
        return;
    }
    et::ITranslationProvider *provider =
        m_plugins.translationProvider(m_translationCombo->currentData().toString());
    if (!provider) {
        QMessageBox::warning(this, tr("Sin traductor"),
                             tr("No hay ningún proveedor de traducción cargado."));
        return;
    }

    const QString source = m_sourceLangCombo->currentData().toString();
    const QString target = m_targetLangCombo->currentData().toString();
    const QVariantMap config = translationConfig(provider);

    // Cada escena es una petición: sus líneas viajan juntas y los plugins usan
    // las anteriores como contexto. Al traducir un solo bloque, los textos
    // anteriores de su escena van en `context`.
    QVector<et::TranslationRequest> requests;
    if (onlySelected) {
        const et::TextBlock *block = m_document.blockAt(currentIndex());
        if (!block || block->text.trimmed().isEmpty()) {
            statusBar()->showMessage(tr("Selecciona un bloque con texto transcrito."), 4000);
            return;
        }
        et::TranslationRequest request;
        request.items.append({block->id, block->text.trimmed()});
        request.context =
            m_document.sceneContextBefore(block->scene, block->id).join(QLatin1Char('\n'));
        requests.append(request);
    } else {
        for (int scene : m_document.sceneNumbers()) {
            const auto items = m_document.translationItemsForScene(scene);
            if (items.isEmpty())
                continue;
            et::TranslationRequest request;
            request.items = items;
            requests.append(request);
        }
        if (requests.isEmpty()) {
            statusBar()->showMessage(tr("No hay textos transcritos para traducir."), 5000);
            return;
        }
    }

    auto control = std::make_shared<TaskControl>(this);
    m_taskControl = control;
    int totalItems = 0;
    for (et::TranslationRequest &request : requests) {
        request.sourceLanguage = source;
        request.targetLanguage = target;
        request.config = config;
        request.control = control.get();
        totalItems += request.items.size();
    }

    m_pendingTranslationTexts.clear();
    for (const et::TranslationRequest &request : requests)
        for (const auto &item : request.items)
            m_pendingTranslationTexts.insert(item.first, item.second);

    setBusy(true, tr("Traduciendo %n bloque(s)…", "", totalItems));
    std::thread([this, provider, requests, control]() {
        et::TranslationResponse combined;
        bool failed = false;
        for (const et::TranslationRequest &request : requests) {
            if (control->isCancelled()) {
                combined.cancelled = true;
                break;
            }
            const et::TranslationResponse response = provider->translate(request);
            if (response.cancelled) {
                combined.cancelled = true;
                break;
            }
            if (!response.ok) {
                combined.ok = false;
                combined.error = response.error;
                failed = true;
                break;
            }
            for (auto it = response.translations.cbegin(); it != response.translations.cend(); ++it)
                combined.translations.insert(it.key(), it.value());
        }
        if (!failed && !combined.cancelled) {
            combined.ok = !combined.translations.isEmpty();
            if (!combined.ok)
                combined.error = tr("El traductor no devolvió ninguna traducción.");
        }
        QMetaObject::invokeMethod(
            this, [this, combined]() { handleTranslation(combined); }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::handleTranslation(const et::TranslationResponse &response)
{
    setBusy(false);
    const QHash<QString, QString> requestedTexts = m_pendingTranslationTexts;
    m_pendingTranslationTexts.clear();

    if (response.cancelled) {
        statusBar()->showMessage(tr("Traducción cancelada. No se aplicó ningún texto."), 6000);
        return;
    }
    if (!response.ok) {
        QMessageBox::warning(this, tr("No se pudo traducir"),
                             response.error + QStringLiteral("\n\n")
                                 + tr("Los textos ya corregidos se conservan."));
        statusBar()->showMessage(tr("Traducción fallida."), 6000);
        return;
    }
    const et::TranslationApplyResult result =
        m_document.applyTranslations(response.translations, requestedTexts);
    refreshBlockList(currentIndex());
    refreshBlockDetails();
    updateWindowTitle();

    QString message = tr("%1 bloque(s) traducidos. Revisa y corrige.").arg(result.applied);
    if (result.keptEdited > 0) {
        message += QStringLiteral(" ")
                   + tr("%n traducción(es) tuya(s) se mantuvieron;", "", result.keptEdited);
    }
    if (result.outdated > 0) {
        message += QStringLiteral(" ")
                   + tr("%n respuesta(s) descartada(s) porque corregiste el texto mientras "
                        "se traducía; vuelve a traducir ese bloque.",
                        "", result.outdated);
    }
    statusBar()->showMessage(message, 9000);
}

void MainWindow::suggestFonts()
{
    if (m_busy) {
        statusBar()->showMessage(tr("Espera a que termine el trabajo en curso para buscar tipografías."),
                                 4000);
        return;
    }
    // Cualquier camino que pida fuentes muestra el panel de la columna izquierda.
    if (QWidget *panel = findChild<QWidget *>(QStringLiteral("fontsPanel"))) {
        if (!panel->isVisible()) {
            panel->setVisible(true);
            if (auto *splitter = findChild<QSplitter *>(QStringLiteral("leftSplitter")))
                splitter->setSizes({160, 360});
            if (m_fontsDockAction && !m_fontsDockAction->isChecked()) {
                const QSignalBlocker blocker(m_fontsDockAction);
                m_fontsDockAction->setChecked(true);
            }
        }
    }
    const int index = currentIndex();
    const et::TextBlock *block = m_document.blockAt(index);
    if (!block || block->text.trimmed().isEmpty()) {
        statusBar()->showMessage(tr("Selecciona un bloque con texto para comparar tipografías."), 4000);
        if (m_fontsLabel)
            m_fontsLabel->setText(tr("Selecciona un bloque con texto para comparar tipografías."));
        return;
    }
    if (m_plugins.fontMatchers().isEmpty()) {
        QMessageBox::warning(this, tr("Sin comparador"),
                             tr("No hay ningún comparador tipográfico cargado."));
        return;
    }

    // El comparador recibe el bloque ya enderezado: un rótulo ladeado se lee
    // como una línea horizontal y deja de penalizar la forma por el giro.
    const QImage blockCrop =
        et::cropBlockRegion(m_document.image(), block->rect, block->polygon, 4);
    if (blockCrop.isNull() || blockCrop.width() < 8 || blockCrop.height() < 8) {
        statusBar()->showMessage(tr("La región no es válida."), 4000);
        return;
    }
    const bool verticalBlock = block->vertical;
    const QString blockText = block->text;

    // Primera sugerencia de la sesión: aquí, y no al arrancar, se registra la
    // carpeta del usuario. Con la biblioteca del experimento son ~10 s, así
    // que el aviso se pinta antes de bloquear el hilo con el registro.
    if (!m_fontLibraryApplied) {
        statusBar()->showMessage(tr("Leyendo tu carpeta de tipografías…"));
        QCoreApplication::processEvents();
        applyFontLibrary(false);
    }

    auto control = std::make_shared<TaskControl>(this);
    m_taskControl = control;
    et::IFontMatcher *matcher = m_plugins.fontMatchers().first();
    et::IOcrProvider *ocrProvider = m_plugins.ocrProvider(m_ocrCombo->currentData().toString());
    const QString ocrLang = ocrLanguage();

    const auto *library = qobject_cast<et::IFontLibraryHost *>(dynamic_cast<QObject *>(matcher));
    setBusy(true, library && library->extraFontFileCount() > 0
                      ? tr("Comparando con el catálogo, las fuentes instaladas y tu carpeta…")
                      : tr("Comparando con el catálogo y las fuentes instaladas…"));
    std::thread([this, matcher, ocrProvider, ocrLang, index, control, blockCrop, verticalBlock, blockText]() {
        // El comparador trabaja con un solo renglón. Si el bloque agrupa varias
        // líneas, se prueban la primera y la más larga con OCR y se queda la
        // que da mejor nota: la primera suele ser la más limpia y la larga la
        // más representativa. El OCR se hace sobre el bloque ya enderezado.
        QVector<QImage> crops;
        QStringList texts;
        if (!verticalBlock && blockCrop.height() > 45 && ocrProvider) {
            et::OcrRequest ocrRequest;
            ocrRequest.image = blockCrop;
            ocrRequest.language = ocrLang;
            const et::OcrResponse ocrResponse = ocrProvider->detect(ocrRequest);
            const et::DetectedRegion *first = nullptr;
            QVector<const et::DetectedRegion *> lines;
            for (const et::DetectedRegion &region : ocrResponse.regions) {
                if (region.text.trimmed().isEmpty())
                    continue;
                if (!first || region.rect.top() < first->rect.top())
                    first = &region;
                lines.append(&region);
            }
            // Hasta tres muestras: las dos más largas y la primera del
            // bloque. El comparador devuelve la mejor nota de todas.
            std::sort(lines.begin(), lines.end(),
                      [](const et::DetectedRegion *a, const et::DetectedRegion *b) {
                          return a->text.trimmed().size() > b->text.trimmed().size();
                      });
            QVector<const et::DetectedRegion *> samples;
            for (int s = 0; s < lines.size() && samples.size() < 3; ++s)
                samples.append(lines.at(s));
            if (first && !samples.contains(first))
                samples.append(first);
            for (const et::DetectedRegion *sample : samples) {
                QImage lineCrop =
                    et::cropBlockRegion(blockCrop, sample->rect, sample->polygon, 0);
                if (lineCrop.width() < 8 || lineCrop.height() < 8)
                    continue;
                crops.append(lineCrop);
                texts.append(sample->text.trimmed());
            }
        }
        if (crops.isEmpty()) {
            crops.append(blockCrop);
            texts.append(blockText);
        }

        et::FontMatchResponse response;
        for (int sample = 0; sample < crops.size(); ++sample) {
            et::FontMatchRequest request;
            request.crop = crops.at(sample);
            request.text = texts.at(sample);
            request.vertical = verticalBlock;
            request.control = control.get();
            const et::FontMatchResponse attempt = matcher->match(request);
            if (attempt.cancelled || !attempt.ok) {
                response = attempt; // conserva el error o la cancelación
                break;
            }
            const double attemptScore = attempt.candidates.isEmpty()
                                            ? 0.0
                                            : attempt.candidates.first().score;
            const double bestScore = response.candidates.isEmpty()
                                         ? -1.0
                                         : response.candidates.first().score;
            if (attemptScore > bestScore)
                response = attempt;
        }
        QMetaObject::invokeMethod(
            this, [this, response, index]() { handleFontMatch(index, response); },
            Qt::QueuedConnection);
    }).detach();
}

void MainWindow::handleFontMatch(int blockIndex, const et::FontMatchResponse &response)
{
    setBusy(false);
    if (response.cancelled) {
        statusBar()->showMessage(tr("Comparación cancelada. No se guardaron candidatas."),
                                 6000);
        return;
    }
    if (!response.ok) {
        QMessageBox::warning(this, tr("No se pudo comparar"), response.error);
        return;
    }
    m_document.setBlockFonts(blockIndex, response.candidates);
    refreshBlockDetails();
    updateWindowTitle();
    // Nada local se parece: se prueba una vez con rotulación descargada de
    // Google Fonts. El guardia evita repetir la búsqueda en bucle.
    // 60 % ya sirve para probar la fuente en el texto: solo por debajo se
    // intenta el respaldo en línea, una vez por sesión.
    const bool weak = response.candidates.isEmpty() || response.candidates.first().score < 0.60;
    if (weak && !m_onlineFontsTried) {
        m_onlineFontsTried = true;
        statusBar()->showMessage(tr("Nada local se parece; se prueban tipografías en línea…"), 6000);
        searchOnlineFonts();
        return;
    }
    if (response.candidates.isEmpty()) {
        statusBar()->showMessage(tr("Sin coincidencia fiable en el catálogo ni en las fuentes del sistema."), 6000);
    } else if (response.candidates.first().score < 0.60) {
        statusBar()->showMessage(
            tr("Ninguna fuente del catálogo o del sistema coincide; la más cercana es %1 (%2 %), "
               "por debajo de lo utilizable.")
                .arg(response.candidates.first().family)
                .arg(qRound(response.candidates.first().score * 100.0)),
            9000);
    } else {
        statusBar()->showMessage(
            tr("%1 alternativas. La primera, %2 (%3 %), es utilizable como punto de partida.")
                .arg(response.candidates.size())
                .arg(response.candidates.first().family)
                .arg(qRound(response.candidates.first().score * 100.0)),
            9000);
    }
}

void MainWindow::searchOnlineFonts()
{
    if (m_busy)
        return;

    const QStringList providers = et::enabledFontProviders();
    if (providers.isEmpty()) {
        const QString message =
            tr("No hay ningún sitio de tipografías activo. Actívalo en Ajustes → Tipografías.");
        if (isVisible())
            QMessageBox::information(this, tr("Tipografías en línea"), message);
        else
            qWarning("%s", qUtf8Printable(message));
        return;
    }

    // Aviso previo visible (no solo en el README): la licencia depende del sitio.
    // En modo sin ventana visible (--app-fonts) no se muestra un modal: el
    // estado se deja en la barra y la licencia queda en cada fila.
    QString licenseInfo = tr("Sitios activos (Ajustes → Tipografías):") + QLatin1Char('\n');
    for (const et::FontProvider &provider : et::fontProviders()) {
        if (providers.contains(provider.id))
            licenseInfo += QStringLiteral("• %1: %2\n").arg(provider.name, provider.license);
    }
    licenseInfo += tr("Descargar no es permiso para vender: revisa la licencia de cada fuente.");
    if (isVisible()) {
        QMessageBox::information(this, tr("Tipografías en línea"), licenseInfo);
    } else {
        qWarning("%s", qUtf8Printable(licenseInfo));
    }
    m_onlineFontsRunning = true;
    setBusy(true, tr("Descargando tipografías en línea (%1)…")
                        .arg(et::fontProviderNames(providers)));
    // La descarga puede tardar minutos: va en su propio hilo para que la
    // ventana siga respondiendo (se puede mover, redibujar y no se congela).
    m_cancelButton->setEnabled(false);

    struct DownloadResult {
        int available = 0;
        int downloaded = 0;
        QString error;
    };
    auto result = std::make_shared<DownloadResult>();
    const QString directory = et::onlineFontsDirectory();
    // Si la página o el bloque usan chino, japonés o coreano, se añaden las
    // fuentes CJK de Google Fonts; si no, la descarga normal no carga varios MB
    // de ideogramas que no se van a usar.
    const auto hasCjkText = [](const QString &sample) {
        for (const QChar ch : sample) {
            const ushort u = ch.unicode();
            if ((u >= 0x3040 && u <= 0x30FF) || (u >= 0x3400 && u <= 0x4DBF)
                || (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0xAC00 && u <= 0xD7AF)
                || (u >= 0xF900 && u <= 0xFAFF) || (u >= 0xFF66 && u <= 0xFF9F))
                return true;
        }
        return false;
    };
    bool includeCjk = false;
    if (const et::TextBlock *block = m_document.blockAt(currentIndex()))
        includeCjk = hasCjkText(block->text);
    for (int i = 0; i < m_document.count() && !includeCjk; ++i) {
        if (const et::TextBlock *block = m_document.blockAt(i))
            includeCjk = hasCjkText(block->text);
    }
    QThread *thread = QThread::create([providers, directory, result, includeCjk] {
        result->available =
            et::ensureOnlineFonts(directory, providers, &result->error, &result->downloaded,
                                  includeCjk);
    });
    connect(thread, &QThread::finished, this, [this, thread, result] {
        thread->deleteLater();
        handleOnlineFonts(result->available, result->downloaded, result->error);
    });
    thread->start();
}

void MainWindow::handleOnlineFonts(int available, int downloaded, const QString &error)
{
    m_onlineFontsRunning = false;
    setBusy(false);

    if (available <= 0) {
        QMessageBox::warning(this, tr("Tipografías en línea"),
                             error.isEmpty()
                                 ? tr("No se pudo descargar ninguna tipografía.")
                                 : error);
        return;
    }

    m_onlineFontsDir = et::onlineFontsDirectory();
    m_onlineFontsTried = true;
    m_fontLibraryApplied = false; // que se registren también estas
    statusBar()->showMessage(
        tr("%1 tipografías en línea listas (%2 nuevas) de: %3. Revisa la licencia de cada fuente.")
            .arg(available)
            .arg(downloaded)
            .arg(et::fontProviderNames(et::enabledFontProviders())),
        12000);
    suggestFonts();
}

void MainWindow::exportReport()
{
    et::ITextExporter *exporter = m_plugins.exporter(m_exporterCombo->currentData().toString());
    if (!exporter) {
        QMessageBox::warning(this, tr("Sin exportador"),
                             tr("No hay ningún exportador cargado."));
        return;
    }
    if (!m_document.hasImage()) {
        statusBar()->showMessage(tr("Abre una imagen antes de exportar."), 4000);
        return;
    }

    et::ExportRequest request;
    request.document = &m_document;
    request.options.onlyTranslations = false;
    const et::ExportResponse response = exporter->build(request);
    if (!response.ok) {
        QMessageBox::warning(this, tr("No se pudo exportar"), response.error);
        return;
    }

    const QString suggested =
        QFileInfo(m_document.imagePath()).absolutePath() + QLatin1Char('/') + response.suggestedFileName;
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Exportar informe"), suggested,
        tr("Texto (*.%1)").arg(exporter->fileExtension()));
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, tr("No se pudo escribir"), file.errorString());
        return;
    }
    file.write(response.data);
    file.close();
    rememberDirectory(path);
    statusBar()->showMessage(tr("Informe exportado: %1").arg(QFileInfo(path).fileName()), 6000);
}

void MainWindow::exportTranslations()
{
    et::ITextExporter *exporter = m_plugins.exporter(m_exporterCombo->currentData().toString());
    if (!exporter) {
        QMessageBox::warning(this, tr("Sin exportador"), tr("No hay ningún exportador cargado."));
        return;
    }
    if (!m_document.hasImage()) {
        statusBar()->showMessage(tr("Abre una imagen antes de exportar."), 4000);
        return;
    }

    et::ExportRequest request;
    request.document = &m_document;
    request.options.onlyTranslations = true;
    const et::ExportResponse response = exporter->build(request);
    if (!response.ok) {
        QMessageBox::warning(this, tr("No se pudo exportar"), response.error);
        return;
    }

    const QString suggested =
        QFileInfo(m_document.imagePath()).absolutePath() + QLatin1Char('/') + response.suggestedFileName;
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Exportar traducciones"), suggested,
        tr("Texto (*.%1)").arg(exporter->fileExtension()));
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, tr("No se pudo escribir"), file.errorString());
        return;
    }
    file.write(response.data);
    file.close();
    rememberDirectory(path);
    statusBar()->showMessage(tr("Traducciones exportadas: %1").arg(QFileInfo(path).fileName()), 6000);
}

void MainWindow::showSettings()
{
    // Las opciones salen de los combos reales de la ventana; el diálogo solo
    // edita su selección. Los cinco combos viven ocultos en la ventana.
    auto comboOptions = [](const QComboBox *combo) {
        QVector<ProviderOption> options;
        for (int i = 0; i < combo->count(); ++i)
            options.append({combo->itemData(i).toString(), combo->itemText(i)});
        return options;
    };
    ProviderSetup setup;
    setup.ocrProviders = comboOptions(m_ocrCombo);
    setup.exporters = comboOptions(m_exporterCombo);
    setup.ocrLanguages = comboOptions(m_ocrLangCombo);
    setup.sourceLanguages = comboOptions(m_sourceLangCombo);
    setup.targetLanguages = comboOptions(m_targetLangCombo);
    setup.ocrId = m_ocrCombo->currentData().toString();
    setup.exporterId = m_exporterCombo->currentData().toString();
    setup.ocrLanguage = m_ocrLangCombo->currentData().toString();
    setup.ocrAlternatives = ocrAlternatives();
    setup.sourceLanguage = m_sourceLangCombo->currentData().toString();
    setup.targetLanguage = m_targetLangCombo->currentData().toString();

    SettingsDialog dialog(this, m_plugins.translationProviders(),
                          m_translationCombo->currentData().toString(), setup);
    connect(&dialog, &SettingsDialog::applyRequested, this,
            [this, &dialog] { applySettings(dialog); });
    if (dialog.exec() != QDialog::Accepted)
        return;
    applySettings(dialog);
}

void MainWindow::applySettings(const SettingsDialog &dialog)
{
    QSettings settings;
    const QString previousLanguage =
        settings.value(QStringLiteral("ui/language"), QStringLiteral("en")).toString();
    settings.setValue(QStringLiteral("ui/language"), dialog.uiLanguage());
    settings.setValue(QStringLiteral("translation/provider"), dialog.translationProvider());
    const int providerIndex = m_translationCombo->findData(dialog.translationProvider());
    if (providerIndex >= 0)
        m_translationCombo->setCurrentIndex(providerIndex);

    // Proveedores e idiomas que ahora se eligen en Ajustes. Se aplican a los
    // combos ocultos; sus señales actualizan el documento y los ajustes.
    auto selectCombo = [](QComboBox *combo, const QString &id) {
        const int index = combo->findData(id);
        if (index >= 0 && index != combo->currentIndex())
            combo->setCurrentIndex(index);
    };
    settings.setValue(QStringLiteral("ocr/provider"), dialog.ocrProvider());
    settings.setValue(QStringLiteral("export/provider"), dialog.exportProvider());
    settings.setValue(QStringLiteral("ocr/language"), dialog.ocrLanguage());
    settings.setValue(QStringLiteral("ocr/alternatives"), dialog.ocrAlternatives());
    settings.setValue(QStringLiteral("translation/source"), dialog.sourceLanguage());
    settings.setValue(QStringLiteral("translation/target"), dialog.targetLanguage());
    selectCombo(m_ocrCombo, dialog.ocrProvider());
    selectCombo(m_exporterCombo, dialog.exportProvider());
    selectCombo(m_ocrLangCombo, dialog.ocrLanguage());
    selectCombo(m_sourceLangCombo, dialog.sourceLanguage());
    selectCombo(m_targetLangCombo, dialog.targetLanguage());
    settings.setValue(QStringLiteral("translation/endpoint"), dialog.endpoint());
    settings.setValue(QStringLiteral("fonts/libraryDirs"),
                      dialog.fontDirectories().join(QLatin1Char(';')));
    const int previousFontResults = et::fontResultLimit();
    et::setFontResultLimit(dialog.fontResultLimit());
    et::setEnabledFontProviders(dialog.fontProviders());
    // La lista de sitios cambió: la próxima búsqueda vuelve a intentarlo.
    m_onlineFontsTried = false;
    if (!et::secure::saveSecret(QStringLiteral("translation/apiKey"), dialog.apiKey())) {
        QMessageBox::warning(this, tr("No se pudo guardar la clave"),
                             tr("El almacén seguro del sistema rechazó la operación; "
                                "la clave no se guardó."));
    }
    applyFontLibrary(true);
    if (et::fontResultLimit() != previousFontResults)
        refreshBlockDetails();
    if (dialog.uiLanguage() != previousLanguage) {
        statusBar()->showMessage(tr("Ajustes aplicados. Reinicia la aplicación para cambiar el idioma."), 8000);
    } else {
        statusBar()->showMessage(tr("Ajustes aplicados."), 3000);
    }
}

void MainWindow::showAbout()
{
    QMessageBox::about(
        this, tr("Acerca de Koma"),
        tr("<h3>Koma %1</h3>"
           "<p>Asistente nativo de transcripción y traducción de imágenes.</p>"
           "<p>Reconoce regiones de texto, guarda sus coordenadas, permite corregir la "
           "transcripción y la traducción y exporta un informe TXT para editar la imagen "
           "en otro programa.</p>"
           "<p>No modifica la imagen, no borra el texto original y no garantiza la "
           "identificación exacta de tipografías.</p>")
            .arg(QCoreApplication::applicationVersion()));
}

QString MainWindow::lastDirectory() const
{
    QSettings settings;
    return settings.value(QStringLiteral("paths/last"),
                          QCoreApplication::applicationDirPath()).toString();
}

void MainWindow::rememberDirectory(const QString &path)
{
    QSettings settings;
    settings.setValue(QStringLiteral("paths/last"), QFileInfo(path).absolutePath());
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_busy) {
        statusBar()->showMessage(tr("Espera a que termine el trabajo en curso."), 4000);
        event->ignore();
        return;
    }
    if (!maybeSave()) {
        event->ignore();
        return;
    }
    event->accept();
}
