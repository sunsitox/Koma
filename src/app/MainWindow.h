#pragma once

#include <QComboBox>
#include <QMainWindow>
#include <QUndoStack>
#include <QVariantMap>
#include <atomic>
#include <memory>

#include "core/Document.h"
#include "core/PluginManager.h"

class QAction;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QDockWidget;
class QScrollArea;
class QSpinBox;
class QTextEdit;
class QVBoxLayout;
class QWidget;

class ImageView;
class SettingsDialog;

/// Look de toda la app (ventana y diálogos). Se aplica en `main()` para que
/// los ajustes y los avisos usen los mismos colores y tamaños que la ventana.
QString komaAppStyleSheet(const QString &style = QStringLiteral("light"));

/// Nombre visible de un idioma («es-MX» → «Español (México)»). Lo usan la
/// ventana, Ajustes y el comparador de tipografías.
QString languageDisplayName(const QString &code);

/// Idioma recordado de un motor de traducción («source» o «target»).
/// Devuelve vacío si ese motor aún no tiene idiomas guardados.
QString rememberedProviderLanguage(const QString &providerId, bool target);
/// Guarda los idiomas del motor activo y también como últimos usados.
void rememberProviderLanguages(const QString &providerId, const QString &source,
                               const QString &target);

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    friend class DocSnapshotCommand;
    explicit MainWindow(QWidget *parent = nullptr);

    /// Abre una imagen o un proyecto desde la línea de comandos.
    void openPath(const QString &path);

    /// Hay un trabajo en curso y la ventana no se puede cerrar todavía.
    bool isBusy() const { return m_busy; }

    /// Selecciona un bloque y pide sus candidatas tipográficas. Lo usa
    /// `--ui-shot` para fotografiar la lista real de la ventana.
    void checkBlock(int index);

    /// Filas visibles de la lista de candidatas, como las pinta la ventana
    /// ("1. Familia | Estilo · 67 %"). Lo usa `--app-fonts` para verificar el
    /// paso de tipografía por la vía real de la app.
    QStringList fontListEntries() const { return m_fontRows; }

    /// Ejecuta el escaneo por la misma ruta que el botón «Detectar texto» y
    /// espera a que termine. Lo usa `--ui-blocks` para comprobar en la ventana
    /// real lo que el usuario ve.
    bool scanNow();
    /// Selecciona un bloque y ejecuta «Separar bloque en líneas».
    bool splitBlockNow(int index);
    /// Selecciona un bloque y ejecuta la acción «Leer» de la ventana. Lo usa
    /// `--read-shot` para que la transcripción venga del OCR real.
    void readBlockForShot(int index);
    /// Ejecuta «Traducir bloque seleccionado» por la ruta de la ventana.
    void translateSelectedForShot();
    /// Valores que usan el escaneo y la traducción. Sirven para comprobar que
    /// Ajustes aplica la selección a los combos ocultos.
    QString ocrProviderId() const { return m_ocrCombo ? m_ocrCombo->currentData().toString() : QString(); }
    QString exporterId() const { return m_exporterCombo ? m_exporterCombo->currentData().toString() : QString(); }
    QString sourceLanguageId() const { return m_sourceLangCombo ? m_sourceLangCombo->currentData().toString() : QString(); }
    QString targetLanguageId() const { return m_targetLangCombo ? m_targetLangCombo->currentData().toString() : QString(); }
    QString translationProviderId() const
    {
        return m_translationCombo ? m_translationCombo->currentData().toString() : QString();
    }
    /// Una línea por bloque: índice, rectángulo, polígono y texto.
    QStringList blockDump() const;
    /// Guarda una captura del visor con los bloques dibujados.
    bool saveViewShot(const QString &path);

protected:
    void closeEvent(QCloseEvent *event) override;
    // Arrastrar una imagen o un proyecto sobre la ventana lo abre igual que el
    // diálogo de Archivo.
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void openImage();
    void openProject();
    bool saveProject();
    bool saveProjectAs();
    void exportReport();
    void exportTranslations();
    void runDetection();
    void translateAll();
    void translateSelected();
    void suggestFonts();
    void cancelCurrentWork();
    void beginAddRegion();
    void beginAddLassoRegion();
    void removeSelectedBlock();
    /// Separa un bloque en una línea por bloque, volviendo a leer su zona.
    void splitSelectedBlock();
    void mergeWithNextBlock();
    void undo();
    void redo();
    void moveBlockUp();
    void moveBlockDown();
    void toggleReviewed();
    void newSceneForSelectedBlock();
    void onBlockSceneChanged(int scene);
    void showSettings();
    /// Guarda y usa los valores del diálogo. Lo comparten Aplicar y Aceptar.
    void applySettings(const SettingsDialog &dialog);
    void showAbout();

    void onBlockSelected(int index);
    void onBlockGeometryChanged(int index);
    void onBlockAngleChanged(double angle);
    void onRegionCreated(const QRectF &imageRect);
    void onPolygonRegionCreated(const QPolygonF &imagePolygon);
    void onBlockListSelectionChanged();
    void onOriginalEdited();
    void onTranslationEdited();
    void onLanguagesChanged();

private:
    void buildActions();
    void buildMenus();
    void buildUi();
    /// Icono de herramienta o panel, coloreado según el estilo guardado.
    QIcon makeToolIcon(const QString &kind) const;
    /// Regenera los iconos de herramientas/paneles tras un cambio de estilo.
    void refreshToolIcons();
    void loadPlugins();
    void refreshProviderCombos();
    /// Rellena origen y destino con los idiomas del proveedor de traducción
    /// activo, conservando la selección previa cuando sigue disponible.
    void refreshLanguageCombos();
    void refreshBlockList(int selectIndex = -1);
    void refreshBlockDetails();
    /// Aplica el tamaño de letra configurado solo a los textos del panel de
    /// detalles (transcripción, traducción, coordenadas y alternativas).
    void applyDetailsTextSize(int pointSize);
    void updateBlockGeometryLabel();
    void updateWindowTitle();
    void setBusy(bool busy, const QString &message = QString());
    void applyDocumentChanged();
    void captureUndoBefore();
    void pushUndo(const QString &label);
    void restoreDocument(const et::Document &doc, int selectedIndex);
    /// Control que comparte con los plugins: cancelación cooperativa y progreso.
    class TaskControl : public et::TaskControl
    {
    public:
        explicit TaskControl(MainWindow *window)
            : m_window(window)
        {
        }
        bool isCancelled() const override { return m_cancelled.load(); }
        bool reportProgress(const QString &stage, int step, int total) override;
        void requestCancel() { m_cancelled.store(true); }

    private:
        MainWindow *m_window;
        std::atomic<bool> m_cancelled{false};
    };

    void handleTaskProgress(const QString &stage, int step, int total);
    void handleDetection(const et::OcrResponse &response, const QString &engine);
    void handleSplitBlock(const et::OcrResponse &response, const QString &blockId);
    /// Idioma con el que se lee: el del selector del OCR, no el de traducción.
    QString ocrLanguage() const;
    /// Lecturas por línea que se piden al OCR (1, 2 o 3), guardadas en Ajustes.
    int ocrAlternatives() const;
    /// Mejora la imagen antes de enviarla al OCR (ajuste opcional).
    bool ocrEnhanceImage() const;
    /// Lee con el OCR el contenido de un bloque, enderezando su recorte según
    /// la inclinación. `replace` sustituye el texto que ya tenga el bloque.
    void readRegionText(const QString &blockId, bool replace = false);
    void handleRegionText(const et::OcrResponse &response, const QString &blockId,
                          bool replace);
    void rereadSelectedBlock();
    void handleTranslation(const et::TranslationResponse &response);
    void handleFontMatch(int blockIndex, const et::FontMatchResponse &response);
    /// Busca fuentes del alfabeto de destino con un estilo parecido al recorte.
    /// Es una opción aparte, a petición del usuario: la búsqueda normal de
    /// glifos no cambia.
    void suggestCrossScriptFonts();
    void handleCrossScriptFonts(int blockIndex, const et::FontMatchResponse &response,
                                const QString &previewText);
    bool maybeSave();
    void startTranslation(bool onlySelected);
    void moveSelectedBlock(int delta);
    QVariantMap translationConfig(et::ITranslationProvider *provider) const;
    int currentIndex() const;
    void applyFontLibrary(bool interactive);
    /// Baja de Google Fonts la rotulación que falte y vuelve a comparar: el
    /// respaldo cuando nada de la laptop se parece al recorte.
    void searchOnlineFonts();
    /// Recibe lo que dejó la descarga en su hilo y vuelve a comparar.
    void handleOnlineFonts(int available, int downloaded, const QString &error);
    void clearFontPreviewRows();
    void addFontSectionLabel(const QString &text);
    void addFontPreviewRow(const QString &title, const QString &detail, const QImage &sample,
                           const QString &sourceUrl, const QString &licenseNote = QString(),
                           const QString &family = QString());
    QString lastDirectory() const;
    void rememberDirectory(const QString &path);

    et::Document m_document;
    et::PluginManager m_plugins;

    ImageView *m_view = nullptr;
    QAction *m_constrainAction = nullptr;
    QListWidget *m_blockList = nullptr;
    QTextEdit *m_originalEdit = nullptr;
    QWidget *m_alternativesBox = nullptr;
    QListWidget *m_alternativesList = nullptr;
    QTextEdit *m_translationEdit = nullptr;
    QLabel *m_coordsLabel = nullptr;
    QDoubleSpinBox *m_angleSpin = nullptr;
    QSpinBox *m_sceneSpin = nullptr;
    QLabel *m_fontsLabel = nullptr;
    QScrollArea *m_fontScroll = nullptr;
    QWidget *m_fontList = nullptr;
    QDockWidget *m_blocksDock = nullptr;
    QDockWidget *m_detailsDock = nullptr;
    QDockWidget *m_fontsDock = nullptr;
    QDockWidget *m_toolsDock = nullptr;
    QByteArray m_defaultDockState;
    QVBoxLayout *m_fontListLayout = nullptr;
    QVBoxLayout *m_fontsLayout = nullptr;
    QStringList m_fontRows;
    /// Equivalentes de estilo en otro abecedario del bloque actual: no se
    /// guardan en el documento, se calculan solo cuando se piden.
    QVector<et::FontCandidate> m_crossFonts;
    int m_crossBlockIndex = -1;
    QString m_crossPreviewText;
    bool m_fontLibraryApplied = false;
    bool m_onlineFontsTried = false;
    bool m_onlineFontsRunning = false;
    QString m_onlineFontsDir;
    QComboBox *m_ocrCombo = nullptr;
    QComboBox *m_ocrLangCombo = nullptr;
    QComboBox *m_translationCombo = nullptr;
    /// Motor cuyos idiomas están en los desplegables ahora mismo.
    QString m_activeTranslationProvider;
    QComboBox *m_sourceLangCombo = nullptr;
    QComboBox *m_targetLangCombo = nullptr;
    QComboBox *m_exporterCombo = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton *m_cancelButton = nullptr;
    std::shared_ptr<TaskControl> m_taskControl;

    QAction *m_addRegionAction = nullptr;
    QAction *m_addLassoAction = nullptr;
    QAction *m_readRegionAction = nullptr;
    QAction *m_removeBlockAction = nullptr;
    QAction *m_splitBlockAction = nullptr;
    QAction *m_mergeNextAction = nullptr;
    QAction *m_undoAction = nullptr;
    QAction *m_redoAction = nullptr;
    QUndoStack *m_undoStack = nullptr;
    et::Document m_undoPendingDoc;
    int m_undoPendingSel = -1;
    bool m_undoPendingValid = false;
    QAction *m_moveUpAction = nullptr;
    QAction *m_moveDownAction = nullptr;
    QAction *m_reviewAction = nullptr;
    QAction *m_newSceneAction = nullptr;

    /// Texto de cada bloque en el momento de solicitar la traducción; sirve
    /// para descartar respuestas que llegan después de una corrección.
    QHash<QString, QString> m_pendingTranslationTexts;

    bool m_updatingUi = false;
    bool m_busy = false;
};
