#include "FontMatcherPlugin.h"

#include "../onnx_ocr/LightFill.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QStandardPaths>
#include <QFileInfo>
#include <QFont>
#include <QHash>
#include <QSet>
#include <QFontDatabase>
#include <QFontInfo>
#include <QMutex>
#include <QFontMetricsF>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QRawFont>
#include <QTransform>
#include <QUrl>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <thread>
#include <utility>
#include <vector>

namespace et {
namespace {

constexpr int kLineHeight = 32;        ///< Alto del mapa de línea normalizado.
constexpr int kGlyphHeight = 24;       ///< Alto del mapa de un glifo.
constexpr double kMinimumScore = 0.35; ///< Sin esto no hay forma parecida que mostrar.
constexpr double kReliableScore = 0.60;///< Coincidencia de forma sostenida, no probabilidad.
constexpr double kRelativeMargin = 0.80;///< Se muestra un conjunto amplio, no solo el primero.
constexpr double kDuplicateSimilarity = 0.93; ///< Casi iguales: se conserva la mejor.

/// Limpia el texto que llega del OCR sin cambiar sus letras: une los espacios
/// sobrantes, quita el espacio antes de un signo de cierre o después de uno de
/// apertura ("TODAY 'S" → "TODAY'S", "patreon .com" → "patreon.com") y
/// unifica signos tipográficos que el OCR confunde con otros (comilla curva,
/// espacio duro, punto medio). Así la fuente candidata se dibuja con el
/// espaciado que de verdad tiene el rótulo.
QString normalizeMatchText(const QString &raw)
{
    QString spaced;
    spaced.reserve(raw.size());
    for (QChar character : raw) {
        if (character == QChar(0x00A0) || character.category() == QChar::Separator_Space)
            character = QLatin1Char(' ');
        else if (character == QChar(0x2018) || character == QChar(0x2019))
            character = QLatin1Char('\'');
        else if (character == QChar(0x201C) || character == QChar(0x201D))
            character = QLatin1Char('"');
        else if (character == QChar(0x00B7) || character == QChar(0x2022))
            character = QLatin1Char('.');
        else if (character == QChar(0x2013) || character == QChar(0x2014))
            character = QLatin1Char('-');
        spaced.append(character);
    }
    spaced = spaced.simplified();
    QString out;
    out.reserve(spaced.size());
    const QString closes = QStringLiteral(".,!?;:%)]}\"\u2026");
    const QString opens = QStringLiteral("([{\"");
    for (int i = 0; i < spaced.size(); ++i) {
        const QChar character = spaced.at(i);
        if (character == QLatin1Char(' ')) {
            if (i + 1 < spaced.size() && closes.contains(spaced.at(i + 1)))
                continue;
            if (!out.isEmpty() && opens.contains(out.back()))
                continue;
        }
        out.append(character);
    }
    return out.trimmed();
}

/// ¿El OCR partió palabras en fragmentos muy cortos? Un token de una letra que
/// no es una palabra de verdad ("A", "I") o varios fragmentos de una o dos
/// letras seguidos delatan una palabra rota ("FI N ISH ED", "U ARE SOCH").
bool looksLikeSplitOcrText(const QString &text)
{
    const QStringList tokens = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (tokens.size() < 2)
        return false;
    int fragments = 0;
    bool hasShortNeighbour = false;
    QVector<int> shortToken(tokens.size(), 0);
    for (int index = 0; index < tokens.size(); ++index) {
        const QString &token = tokens.at(index);
        int letters = 0;
        for (const QChar character : token) {
            if (character.isLetter())
                ++letters;
        }
        if (letters == 0)
            continue;
        if (letters == 1) {
            const QChar only = token.at(0).toLower();
            if (only != QLatin1Char('a') && only != QLatin1Char('i'))
                return true;
        }
        if (letters <= 2 && letters == token.size()) {
            ++fragments;
            shortToken[index] = 1;
        }
    }
    // Una palabra normal de dos letras («WE», «TO», «GO») no es un trozo de
    // palabra: solo se sospecha de partición cuando hay dos trozos cortos
    // seguidos, como en «FI N ISH ED».
    for (int index = 1; index < shortToken.size(); ++index) {
        if (shortToken.at(index) && shortToken.at(index - 1)) {
            hasShortNeighbour = true;
            break;
        }
    }
    return tokens.size() >= 3 && fragments * 2 >= tokens.size() && hasShortNeighbour;
}
constexpr int kCandidateBudget = 800;  ///< Estilos rasterizados tras el prefiltro.
constexpr double kAspectWindow = 2.2;  ///< Solo descarta lo que no puede corresponder.
constexpr int kMaxCandidates = 20;     ///< Tamaño del conjunto que se devuelve.

// Filtro de clase: una fuente rotulada a mano se dibuja con muchos nodos de
// contorno para el recorrido que tiene; una grotesca constructiva, con pocos.
// El valor absoluto depende de qué letras lleva el texto, así que se compara
// con la mediana de lo instalado para ese mismo texto: en las pruebas, las
// grotescas quedan entre 0,54 y 1,18 veces la mediana y la rotulación entre
// 1,47 y 7,05. El umbral se sitúa por encima de las grotescas y por debajo de
// la rotulación más simple (Comic Neue 1,47, Handlee 1,49).
constexpr double kLetteringNodesRatio = 1.35;
// Tolerancias medidas sobre lo instalado, no ajustadas a ningún recorte: la
// inclinación estimada a 20 px varía ±0,4 entre fuentes del mismo estilo, así
// que el filtro descarta lo que no puede ser la misma voz, no lo que no es
// idéntico. El grosor se atenúa al difuminarse la tinta del recorte.
constexpr double kSlantTolerance = 0.40;        ///< Tangente.
constexpr double kWeightRatioLow = 0.60;        ///< Grosor admisible frente al recorte.
constexpr double kWeightRatioHigh = 1.70;
constexpr double kWidthTolerance = 1.30;        ///< Proporción de línea admisible.
// Un conjunto más corto que esto no sirve para comparar a ojo: si las
// comprobaciones de inclinación o grosor lo dejan por debajo, se relajan antes
// que mostrar cuatro muestras y esconder el resto de la clase.
constexpr int kMinimumClassSet = 8;
/// Ninguna lista baja de aquí: el filtro reordena, no recorta.
constexpr int kMinimumCandidates = 5;

// Respaldo en línea: familias descargadas de Google Fonts (OFL), Fontsource
// (archivo libre, OFL/Apache), Fontshare (gratis personal y comercial, no OFL),
// DaFont (licencia por fuente, muchas solo personales) y Font Squirrel
// (verificado para uso comercial). No es un catálogo incluido: vive en %APPDATA%.
static const QSet<QString> googleFamilySlugs = {
    QStringLiteral("Permanent Marker"), QStringLiteral("Luckiest Guy"),
    QStringLiteral("Bungee"), QStringLiteral("Titan One"), QStringLiteral("Sigmar One"),
    QStringLiteral("Chewy"), QStringLiteral("Slackey"), QStringLiteral("Creepster"),
    QStringLiteral("Gloria Hallelujah"), QStringLiteral("Rock Salt"),
    QStringLiteral("Amatic SC"), QStringLiteral("Caveat Brush"), QStringLiteral("Sedgwick Ave"),
    QStringLiteral("Sriracha"), QStringLiteral("Schoolbell"), QStringLiteral("Reenie Beanie"),
    QStringLiteral("Mansalva"), QStringLiteral("Balsamiq Sans"), QStringLiteral("Rowdies"),
    QStringLiteral("Lilita One"), QStringLiteral("Boogaloo"), QStringLiteral("Knewave"),
    QStringLiteral("Fugaz One"), QStringLiteral("Carter One"),
    QStringLiteral("Bubblegum Sans"), QStringLiteral("Baloo 2"), QStringLiteral("Fredoka"),
    QStringLiteral("Mali"), QStringLiteral("Itim"), QStringLiteral("Pridi"), QStringLiteral("K2D"),
    QStringLiteral("Bai Jamjuree"), QStringLiteral("Chakra Petch"), QStringLiteral("Sniglet"),
    QStringLiteral("Griffy"), QStringLiteral("Loved by the King"),
    QStringLiteral("Just Another Hand"), QStringLiteral("Nothing You Could Do"),
    QStringLiteral("Homemade Apple"),
    // Rotulación de cómic y rótulos con contorno: letras gruesas, redondeadas
    // o inclinadas parecidas a las de "I'M FLYING!?", "EVER!" y "HELP!".
    QStringLiteral("Londrina Solid"), QStringLiteral("Londrina Shadow"),
    QStringLiteral("Londrina Outline"), QStringLiteral("Chango"),
    QStringLiteral("Spicy Rice"), QStringLiteral("Risque"), QStringLiteral("Ribeye"),
    QStringLiteral("Lalezar"), QStringLiteral("Kavoon"), QStringLiteral("Modak"),
    QStringLiteral("Rammetto One"), QStringLiteral("Rubik Bubbles"),
    QStringLiteral("Rubik Wet Paint"), QStringLiteral("Bagel Fat One"),
    QStringLiteral("Grandstander"), QStringLiteral("Bakbak One"),
    QStringLiteral("Shrikhand"), QStringLiteral("Coiny"), QStringLiteral("Bowlby One"),
    QStringLiteral("Ewert"), QStringLiteral("Racing Sans One"),
    QStringLiteral("Kaushan Script"), QStringLiteral("Oleo Script"),
    QStringLiteral("Pacifico"),
    // Cuarta tanda: rotulación de cómic y manuscrita de bocadillo muy usada.
    QStringLiteral("Bangers"), QStringLiteral("Comic Neue"),
    QStringLiteral("Chicle"), QStringLiteral("Passion One"),
    QStringLiteral("Gochi Hand"), QStringLiteral("Indie Flower"),
    QStringLiteral("Architects Daughter"), QStringLiteral("Covered By Your Grace"),
    QStringLiteral("Just Me Again Down Here"), QStringLiteral("Patrick Hand"),
    QStringLiteral("Shadows Into Light"), QStringLiteral("Shadows Into Light Two"),
    QStringLiteral("Kalam"), QStringLiteral("Handlee"), QStringLiteral("Caveat"),
    QStringLiteral("Neucha"), QStringLiteral("Pangolin"), QStringLiteral("Bad Script"),
    QStringLiteral("Marck Script"), QStringLiteral("Underdog"),
    QStringLiteral("Pompiere"), QStringLiteral("Short Stack"),
    QStringLiteral("Coming Soon"), QStringLiteral("Crafty Girls"),
    QStringLiteral("Walter Turncoat"), QStringLiteral("Patrick Hand SC"),
    QStringLiteral("Faster One"), QStringLiteral("Sonsie One"),
    QStringLiteral("Delius"), QStringLiteral("Bowlby One SC"),
    // CJK en línea: solo se descargan cuando el bloque usa escritura CJK.
    QStringLiteral("Noto Sans JP"), QStringLiteral("Yusei Magic"),
    QStringLiteral("Hachi Maru Pop"), QStringLiteral("Dela Gothic One"),
    QStringLiteral("Noto Sans KR"), QStringLiteral("Nanum Pen Script"),
    QStringLiteral("Jua"), QStringLiteral("Do Hyeon"),
    QStringLiteral("Noto Sans SC"), QStringLiteral("ZCOOL KuaiLe"),
    QStringLiteral("Ma Shan Zheng"), QStringLiteral("Long Cang"),
};

static const QHash<QString, QString> daFontSlugs = {
    // Slugs de la página de DaFont (con guiones), no del parámetro de descarga.
    {QStringLiteral("Anime Ace"), QStringLiteral("anime-ace-bb")},
    {QStringLiteral("Digital Strip"), QStringLiteral("digital_strip")},
    {QStringLiteral("Komika Text"), QStringLiteral("komika-text")},
    {QStringLiteral("Expressway"), QStringLiteral("expressway")},
};

static const QSet<QString> squirrelFamilies = {
    QStringLiteral("Komika Text"), QStringLiteral("Vollkorn"), QStringLiteral("Delius"),
    QStringLiteral("Handlee"), QStringLiteral("Caveat"),
    QStringLiteral("Indie Flower"), QStringLiteral("Architects Daughter"),
    QStringLiteral("Kalam"), QStringLiteral("Pompiere"), QStringLiteral("Short Stack"),
    QStringLiteral("Passion One"), QStringLiteral("Permanent Marker"),
    QStringLiteral("Luckiest Guy"), QStringLiteral("Bungee"), QStringLiteral("Titan One"),
    QStringLiteral("Boogaloo"), QStringLiteral("Sniglet"), QStringLiteral("Pacifico"),
    QStringLiteral("Bubblegum Sans"),
};

/// Fontsource: familia y su nombre en la web del archivo.
static const QHash<QString, QString> fontSourceSlugs = {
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

/// Open Font Library: familia y nombre del proyecto en la web.
static const QHash<QString, QString> openFontLibrarySlugs = {
    {QStringLiteral("Obuu"), QStringLiteral("obuu")},
    {QStringLiteral("Sixrow"), QStringLiteral("sixrow")},
    {QStringLiteral("The Alarm"), QStringLiteral("the-alarm")},
    {QStringLiteral("Destroya"), QStringLiteral("destroya")},
    {QStringLiteral("Silverblade"), QStringLiteral("silverblade")},
    {QStringLiteral("Patchwork"), QStringLiteral("patchwork")},
    {QStringLiteral("Sputnik"), QStringLiteral("sputnik")},
    {QStringLiteral("Monumental"), QStringLiteral("monumental")},
    {QStringLiteral("Funtype"), QStringLiteral("funtype")},
    {QStringLiteral("Clayborn"), QStringLiteral("clayborn")},
};

/// FontPicnic: familia y su carpeta en la web.
static const QHash<QString, QString> fontPicnicSlugs = {
    {QStringLiteral("Coiny"), QStringLiteral("coiny")},
    {QStringLiteral("Shrikhand"), QStringLiteral("shrikhand")},
    {QStringLiteral("Abril Fatface"), QStringLiteral("abrilfatface")},
    {QStringLiteral("Kalam"), QStringLiteral("kalam")},
    {QStringLiteral("Shadows Into Light"), QStringLiteral("shadowsintolight")},
};

/// Velvetyne: familia y su carpeta en la web.
static const QHash<QString, QString> velvetyneSlugs = {
    {QStringLiteral("Daubenton"), QStringLiteral("daubenton")},
    {QStringLiteral("Boeticher"), QStringLiteral("boeticher")},
    {QStringLiteral("Format 1452"), QStringLiteral("format-1452")},
    {QStringLiteral("Victorianna"), QStringLiteral("victorianna")},
    {QStringLiteral("Mourier"), QStringLiteral("mourier")},
    {QStringLiteral("Lment"), QStringLiteral("lment")},
    {QStringLiteral("Trickster"), QStringLiteral("trickster")},
    {QStringLiteral("Typefesse"), QStringLiteral("typefesse")},
};

/// Collletttivo: familia y su carpeta en la web.
static const QHash<QString, QString> collletttivoSlugs = {
    {QStringLiteral("Absans"), QStringLiteral("absans")},
    {QStringLiteral("Apfel Grotezk"), QStringLiteral("apfel-grotezk")},
    {QStringLiteral("Aujournuit"), QStringLiteral("aujournuit")},
    {QStringLiteral("Borges"), QStringLiteral("borges")},
    {QStringLiteral("Coconat"), QStringLiteral("coconat")},
    {QStringLiteral("Halibut"), QStringLiteral("halibut")},
    {QStringLiteral("Mattone"), QStringLiteral("mattone")},
    {QStringLiteral("Ortica"), QStringLiteral("ortica")},
};

/// DaFont: mapa completo (la lista de slugs de OnlineFonts.cpp).
static const QHash<QString, QString> daFontFullSlugs = {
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

/// FontMeme: slug de la fuente (la ficha es fontmeme.com/fonts/<slug>-font/).
static const QHash<QString, QString> fontMemeSlugs = {
    {QStringLiteral("Bangers"), QStringLiteral("bangers")},
    {QStringLiteral("Komika Text"), QStringLiteral("komika-text")},
    {QStringLiteral("Action Man"), QStringLiteral("action-man")},
    {QStringLiteral("Komika Title"), QStringLiteral("komika-title")},
    {QStringLiteral("Badaboom BB"), QStringLiteral("badaboom-bb")},
    {QStringLiteral("Digital Strip"), QStringLiteral("digital-strip")},
    {QStringLiteral("Manga Temple"), QStringLiteral("manga-temple")},
    {QStringLiteral("Adam Warren Pro"), QStringLiteral("adam-warren-pro")},
    {QStringLiteral("SF Cartoonist Hand"), QStringLiteral("sf-cartoonist-hand")},
    {QStringLiteral("VTC Letterer Pro"), QStringLiteral("vtc-letterer-pro")},
    {QStringLiteral("Xtradex"), QStringLiteral("xtradex")},
};

/// FontDownload: slug de la fuente.
static const QHash<QString, QString> fontDownloadSlugs = {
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

/// FontGet: slug de la fuente.
static const QHash<QString, QString> fontGetSlugs = {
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

/// Fontshare (Indian Type Foundry): familia y su nombre en la web.
static const QHash<QString, QString> fontShareSlugs = {
    {QStringLiteral("Comico"), QStringLiteral("comico")},
    {QStringLiteral("Boxing"), QStringLiteral("boxing")},
    {QStringLiteral("Tanker"), QStringLiteral("tanker")},
    {QStringLiteral("Striper"), QStringLiteral("striper")},
    {QStringLiteral("Chubbo"), QStringLiteral("chubbo")},
    {QStringLiteral("Technor"), QStringLiteral("technor")},
};

bool isOnlineFamily(const QString &family, const QStringList &extraDirs,
                    const QSet<QString> &extraNames)
{
    bool onlineDir = false;
    for (const QString &dir : extraDirs) {
        if (dir.contains(QStringLiteral("online-fonts"))) {
            onlineDir = true;
            break;
        }
    }
    if (!onlineDir)
        return false;
    // Solo de verdad en línea si la familia vino de las carpetas extra
    // (o coincide con una lista en línea conocida). Así Arial (sistema)
    // conserva su aviso de sistema.
    if (extraNames.contains(family))
        return true;
    if (googleFamilySlugs.contains(family) || daFontSlugs.contains(family)
        || daFontFullSlugs.contains(family) || squirrelFamilies.contains(family)
        || fontSourceSlugs.contains(family) || fontShareSlugs.contains(family)
        || openFontLibrarySlugs.contains(family) || fontPicnicSlugs.contains(family)
        || velvetyneSlugs.contains(family) || collletttivoSlugs.contains(family)
        || fontMemeSlugs.contains(family) || fontDownloadSlugs.contains(family)
        || fontGetSlugs.contains(family))
        return true;
    return false;
}

/// Mapa de cobertura de tinta ya normalizado.
///
/// `coverage` usa 0 para el fondo y 255 para el trazo pleno, conserva la
/// proporción ancho/alto de la tinta y tiene una altura fija para poder
/// comparar mapas de distinto tamaño original.
struct InkShape {
    QImage coverage;
    /// Copia suavizada una sola vez: comparar no debe repetir el filtro.
    QImage soft;
    double aspect = 0.0;
    double density = 0.0;
    /// Alto de la tinta antes de normalizar, en píxeles de la imagen de origen.
    int nativeHeight = 0;
    bool valid = false;
};

/// Complejidad de contorno del mapa: píxeles de tinta adyacentes al fondo,
/// normalizados por el número de caracteres. Proxy de nodos de trazo
/// comparable entre recorte y candidato.
double boundaryComplexity(const QImage &coverage, int letterCount)
{
    if (coverage.isNull() || coverage.width() < 2 || coverage.height() < 2)
        return 0.0;
    int boundary = 0;
    for (int y = 0; y < coverage.height(); ++y) {
        for (int x = 0; x < coverage.width(); ++x) {
            if (coverage.constScanLine(y)[x] >= 96)
                continue; // fondo, no tinta
            // píxel de tinta: cuenta si algún vecino es fondo
            bool hasBg = false;
            const int dx[4] = {-1, 1, 0, 0};
            const int dy[4] = {0, 0, -1, 1};
            for (int k = 0; k < 4; ++k) {
                const int nx = x + dx[k];
                const int ny = y + dy[k];
                if (nx < 0 || ny < 0 || nx >= coverage.width()
                    || ny >= coverage.height()) {
                    hasBg = true;
                    break;
                }
                if (coverage.constScanLine(ny)[nx] < 96) {
                    hasBg = true;
                    break;
                }
            }
            if (hasBg)
                ++boundary;
        }
    }
    return static_cast<double>(boundary)
           / std::max(1, letterCount * coverage.height());
}

/// Convierte un recorte o un render en un mapa de cobertura con la tinta
/// siempre clara (255) sobre fondo 0, con independencia de la polaridad.
QImage trimToDominantLine(const QImage &coverage);
QImage pruneBorderComponents(const QImage &coverage);

QImage coverageFromImage(const QImage &source, int letters = 0)
{
    if (source.isNull())
        return {};

    const QImage gray = source.convertToFormat(QImage::Format_Grayscale8);
    const int width = gray.width();
    const int height = gray.height();
    if (width < 2 || height < 2)
        return {};

    qint64 histogram[256] = {0};
    for (int y = 0; y < height; ++y) {
        const uchar *row = gray.constScanLine(y);
        for (int x = 0; x < width; ++x)
            ++histogram[row[x]];
    }
    const qint64 total = static_cast<qint64>(width) * height;
    auto levelAt = [&histogram, total](double fraction) {
        qint64 accumulated = 0;
        const qint64 limit = std::max<qint64>(1, static_cast<qint64>(total * fraction));
        for (int value = 0; value < 256; ++value) {
            accumulated += histogram[value];
            if (accumulated >= limit)
                return value;
        }
        return 255;
    };
    int darkest = levelAt(0.004);
    int lightest = levelAt(0.996);
    // El umbral de Otsu separa tinta y fondo. Los percentiles 0,4/99,6 fallan
    // cuando el trazo es fino o la imagen trae ruido: la cola del ruido del
    // fondo entra como «lo más oscuro», el rango se encoge y cada mota pasa a
    // ser tinta; el recorte entero parece tinta y se pierde la proporción real
    // de la letra. Con el nivel medio de cada clase el ruido queda fuera.
    qint64 sumAll = 0;
    for (int value = 0; value < 256; ++value)
        sumAll += static_cast<qint64>(value) * histogram[value];
    qint64 weightLow = 0;
    qint64 sumLow = 0;
    double bestVariance = -1.0;
    int otsu = -1;
    for (int value = 0; value < 256; ++value) {
        weightLow += histogram[value];
        if (weightLow == 0)
            continue;
        const qint64 weightHigh = total - weightLow;
        if (weightHigh == 0)
            break;
        sumLow += static_cast<qint64>(value) * histogram[value];
        const double meanLow = static_cast<double>(sumLow) / weightLow;
        const double meanHigh =
            static_cast<double>(sumAll - sumLow) / weightHigh;
        const double variance = static_cast<double>(weightLow) * weightHigh
            * (meanLow - meanHigh) * (meanLow - meanHigh);
        if (variance > bestVariance) {
            bestVariance = variance;
            otsu = value;
        }
    }
    if (otsu >= 0) {
        qint64 lowCount = 0;
        qint64 lowSum = 0;
        qint64 highCount = 0;
        qint64 highSum = 0;
        for (int value = 0; value < 256; ++value) {
            if (value <= otsu) {
                lowCount += histogram[value];
                lowSum += static_cast<qint64>(value) * histogram[value];
            } else {
                highCount += histogram[value];
                highSum += static_cast<qint64>(value) * histogram[value];
            }
        }
        if (lowCount > 0 && highCount > 0) {
            darkest = static_cast<int>(std::lround(
                static_cast<double>(lowSum) / lowCount));
            lightest = static_cast<int>(std::lround(
                static_cast<double>(highSum) / highCount));
        }
    }
    if (lightest - darkest < 12)
        return {}; // Sin contraste: no hay texto que comparar.

    // La tinta es la minoría casi siempre, pero una letra gruesa y pegada
    // puede pasar de la mitad del recorte. Decide el borde: el papel ocupa el
    // marco del recorte y la tinta no. Así una línea densa no se invierte y
    // una letra clara sobre fondo negro tampoco.
    const int middle = (darkest + lightest) / 2;
    qint64 borderHistogram[256] = {0};
    qint64 borderTotal = 0;
    const auto addBorder = [&borderHistogram, &borderTotal](int value) {
        ++borderHistogram[value];
        ++borderTotal;
    };
    for (int x = 0; x < width; ++x) {
        addBorder(gray.constScanLine(0)[x]);
        addBorder(gray.constScanLine(height - 1)[x]);
    }
    for (int y = 1; y < height - 1; ++y) {
        addBorder(gray.constScanLine(y)[0]);
        addBorder(gray.constScanLine(y)[width - 1]);
    }
    int borderMedian = middle;
    qint64 seen = 0;
    for (int value = 0; value < 256; ++value) {
        seen += borderHistogram[value];
        if (seen * 2 >= borderTotal) {
            borderMedian = value;
            break;
        }
    }
    // 1) Un marco claro decide solo: el papel ocupa el borde.
    // 2) Si el marco es ambiguo (recorte pegado a la tinta), decide el
    //    degradado: el papel es liso y la tinta tiene bordes.
    bool borderSaysDark = false;
    if (borderMedian >= middle + 40) {
        borderSaysDark = true;
    } else if (borderMedian <= middle - 40) {
        borderSaysDark = false;
    } else {
        double darkGradient = 0.0;
        double lightGradient = 0.0;
        qint64 darkCount = 0;
        qint64 lightCount = 0;
        for (int y = 0; y + 1 < height; ++y) {
            const uchar *row = gray.constScanLine(y);
            const uchar *next = gray.constScanLine(y + 1);
            for (int x = 0; x + 1 < width; ++x) {
                const int value = row[x];
                const double gradient = std::abs(value - row[x + 1])
                                        + std::abs(value - next[x]);
                if (value <= middle) {
                    darkGradient += gradient;
                    ++darkCount;
                } else {
                    lightGradient += gradient;
                    ++lightCount;
                }
            }
        }
        const double darkMean = darkCount ? darkGradient / darkCount : 0.0;
        const double lightMean = lightCount ? lightGradient / lightCount : 1.0;
        borderSaysDark = darkMean < lightMean;
    }

    const double span = std::max(1.0, static_cast<double>(lightest - darkest));
    const auto build = [&](bool darkIsInk) {
        QImage coverage(width, height, QImage::Format_Grayscale8);
        for (int y = 0; y < height; ++y) {
            const uchar *row = gray.constScanLine(y);
            uchar *out = coverage.scanLine(y);
            for (int x = 0; x < width; ++x) {
                const double raw = darkIsInk ? (lightest - row[x]) / span
                                             : (row[x] - darkest) / span;
                // El ruido de compresión no debe contar como trazo.
                const double value = raw <= 0.15 ? 0.0 : std::min(1.0, raw);
                out[x] = static_cast<uchar>(std::lround(value * 255.0));
            }
        }
        return coverage;
    };
    const QImage darkCoverage = build(true);
    const QImage lightCoverage = build(false);

    // Coherencia de la segmentación: en la lectura correcta las cajas de los
    // glifos tienen alturas parecidas. En la invertida el papel forma un bloque
    // único o cajas de altura muy dispar. Esta es la prueba que decide; el
    // borde y el degradado solo desempatan.
    struct Reading {
        int runs = 0;
        double spread = 9.0;
    };
    const auto quality = [](const QImage &coverage) {
        Reading reading;
        if (coverage.isNull())
            return reading;
        const int width = coverage.width();
        const int height = coverage.height();
        std::vector<uchar> ink(static_cast<size_t>(width), 0);
        for (int x = 0; x < width; ++x) {
            for (int y = 0; y < height && !ink[x]; ++y)
                ink[x] = coverage.constScanLine(y)[x] >= 96 ? 1 : 0;
        }
        std::vector<double> heights;
        int index = 0;
        while (index < width) {
            while (index < width && !ink[index])
                ++index;
            if (index >= width)
                break;
            const int start = index;
            while (index < width && ink[index])
                ++index;
            int top = height;
            int bottom = -1;
            for (int x = start; x < index; ++x) {
                for (int y = 0; y < height; ++y) {
                    if (coverage.constScanLine(y)[x] < 96)
                        continue;
                    top = std::min(top, y);
                    bottom = std::max(bottom, y);
                }
            }
            if (bottom >= top)
                heights.push_back(static_cast<double>(bottom - top + 1) / height);
        }
        reading.runs = static_cast<int>(heights.size());
        if (heights.size() > 1) {
            double mean = 0.0;
            for (double value : heights)
                mean += value;
            mean /= heights.size();
            double variance = 0.0;
            for (double value : heights)
                variance += (value - mean) * (value - mean);
            reading.spread = std::sqrt(variance / heights.size());
        }
        return reading;
    };
    // Proporción por letra: una línea de N letras mide entre 0,3 y 1,6 veces
    // su alto por letra. La lectura que se sale de ese rango está invertida
    // (el papel como tinta da una línea casi cuadrada). Esto rescata recortes
    // con borde claro, donde el marco engaña a la regla del borde.
    const auto lineAspect = [](const QImage &coverage) {
        int left = coverage.width();
        int right = -1;
        int top = coverage.height();
        int bottom = -1;
        for (int y = 0; y < coverage.height(); ++y) {
            const uchar *row = coverage.constScanLine(y);
            for (int x = 0; x < coverage.width(); ++x) {
                if (row[x] < 96)
                    continue;
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }
        if (right <= left || bottom <= top)
            return 0.0;
        return static_cast<double>(right - left + 1) / (bottom - top + 1);
    };
    const Reading darkReading = quality(darkCoverage);
    const Reading lightReading = quality(lightCoverage);
    const bool darkValid = darkReading.runs >= 3;
    const bool lightValid = lightReading.runs >= 3;
    bool useDark = borderSaysDark;
    if (darkValid != lightValid) {
        useDark = darkValid;
    } else if (darkValid && lightValid
               && std::abs(darkReading.spread - lightReading.spread) > 0.02) {
        useDark = darkReading.spread < lightReading.spread;
    }
    
    // La lectura correcta aísla un renglón; la invertida deja el recorte
    // entero como una sola banda (el fondo es tinta y no hay huecos). Si una
    // lectura recorta a menos del 70% del alto y la otra no, gana la primera.
    // Solo se aplica cuando el recorte es más alto de lo que pide una línea:
    // señal de que el OCR juntó dos renglones. En un renglón normal la regla
    // no entra y no cambia nada.
    const double expectedHeight = width / static_cast<double>(std::max(1, letters)) / 0.6;
    const bool tallCrop = letters >= 6 && height > expectedHeight * 1.6;
    if (tallCrop) {
        const int darkTrim = trimToDominantLine(darkCoverage).height();
        const int lightTrim = trimToDominantLine(lightCoverage).height();
        const bool darkSelective = darkTrim * 10 < height * 7;
        const bool lightSelective = lightTrim * 10 < height * 7;
        if (darkSelective != lightSelective)
            useDark = darkSelective;
    }
    if (tallCrop) {
        const double perLetter = 0.6;
        const auto distance = [letters, perLetter](double aspect) {
            if (aspect <= 0.0)
                return 9.0;
            return std::abs(std::log(aspect / letters / perLetter));
        };
        const double darkDistance = distance(lineAspect(trimToDominantLine(darkCoverage)));
        const double lightDistance = distance(lineAspect(trimToDominantLine(lightCoverage)));
        if (std::abs(darkDistance - lightDistance) > 0.35)
            useDark = darkDistance < lightDistance;
    }
    if (useDark)
        return darkCoverage;
    const QImage pruned = pruneBorderComponents(lightCoverage);
    // Si la poda eliminó toda la tinta (recorte con texto pegado al borde),
    // se conserva la cobertura sin podar para no devolver un recorte vacío.
    qint64 prunedInk = 0;
    for (int y = 0; y < pruned.height(); ++y) {
        const uchar *row = pruned.constScanLine(y);
        for (int x = 0; x < pruned.width(); ++x)
            if (row[x] >= 96)
                ++prunedInk;
    }
    return prunedInk > 0 ? pruned : lightCoverage;
}

void soften(QImage &image);

/// Cobertura de la tinta a partir del relleno de color de un rótulo.
///
/// Rótulos de cómic con relleno de color (azul, verde, rosa) dentro de un
/// contorno negro sobre fondo claro: la cobertura en gris se queda con la
/// silueta del contorno y las letras salen como huecos. Los píxeles saturados
/// son solo el relleno de las letras. Devuelve nulo si la máscara no parece
/// un relleno de texto (fracción de color, alto y varios trazos separados).
QImage coloredFillCoverage(const QImage &source)
{
    if (source.isNull())
        return {};
    const QImage rgb = source.convertToFormat(QImage::Format_RGB32);
    if (rgb.isNull())
        return {};
    const int width = rgb.width();
    const int height = rgb.height();
    QImage mask(width, height, QImage::Format_Grayscale8);
    mask.fill(0);
    int colored = 0;
    int top = height;
    int bottom = -1;
    for (int y = 0; y < height; ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        uchar *out = mask.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const QRgb pixel = line[x];
            const int high = std::max({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            const int low = std::min({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            if (high - low >= 60 && high >= 100) {
                out[x] = 255;
                ++colored;
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }
    }
    const qint64 total = static_cast<qint64>(width) * height;
    if (bottom < top || colored * 100 < total * 3 || colored * 100 > total * 55)
        return {};
    if ((bottom - top + 1) * 100 < height * 40)
        return {};
    // Varios trazos separados: letras, no una mancha de fondo.
    int runs = 0;
    bool inRun = false;
    for (int x = 0; x < width; ++x) {
        bool ink = false;
        for (int y = 0; y < height && !ink; ++y)
            ink = mask.constScanLine(y)[x] != 0;
        if (ink && !inRun)
            ++runs;
        inRun = ink;
    }
    if (runs < 3)
        return {};
    return mask;
}

/// Cobertura del relleno claro interior de un rótulo con contorno oscuro.
///
/// La máscara de relleno blanco de LightFill.h exige blanco puro (>= 235);
/// en muchas viñetas el relleno es blanco apagado o crema (200-240) y el
/// fondo es claro, así que esa máscara no se activa y la cobertura en gris
/// se queda con el contorno (letras huecas). Aquí el umbral se calcula del
/// propio recorte por percentiles de luminancia y solo se conservan los
/// componentes claros que no tocan el borde y que están rodeados de trazo
/// oscuro; el fondo claro pegado al marco se descarta. Devuelve nulo si la
/// máscara no parece un relleno de texto.
QImage lightFillCoverage(const QImage &source, int *inkPercent = nullptr)
{
    if (inkPercent)
        *inkPercent = 0;
    if (source.isNull())
        return {};
    const QImage rgb = source.convertToFormat(QImage::Format_RGB32);
    const int width = rgb.width();
    const int height = rgb.height();
    const int total = width * height;
    if (width < 8 || height < 8 || total < 200)
        return {};
    std::vector<uchar> lum(static_cast<size_t>(total), 0);
    qint64 histogram[256] = {0};
    for (int y = 0; y < height; ++y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        uchar *out = lum.data() + static_cast<size_t>(y) * width;
        for (int x = 0; x < width; ++x) {
            const QRgb pixel = row[x];
            const int value = (qRed(pixel) * 77 + qGreen(pixel) * 150 + qBlue(pixel) * 29) >> 8;
            out[x] = static_cast<uchar>(value);
            ++histogram[value];
        }
    }
    const auto levelAt = [&histogram, total](double fraction) {
        qint64 accumulated = 0;
        const qint64 limit = std::max<qint64>(1, static_cast<qint64>(total * fraction));
        for (int value = 0; value < 256; ++value) {
            accumulated += histogram[value];
            if (accumulated >= limit)
                return value;
        }
        return 255;
    };
    const int darkest = levelAt(0.004);
    const int lightest = levelAt(0.996);
    const int span = lightest - darkest;
    if (span < 40)
        return {}; // Sin contraste claro/oscuro: no hay relleno que separar.
    const int lightThreshold = darkest + (span * 72) / 100;
    const int darkThreshold = darkest + (span * 40) / 100;
    std::vector<uchar> light(static_cast<size_t>(total), 0);
    for (int index = 0; index < total; ++index)
        light[static_cast<size_t>(index)] = lum[static_cast<size_t>(index)] >= lightThreshold ? 1 : 0;
    // Contorno oscuro con margen de 1 px (halo de antialias).
    const auto darkNear = [&lum, width, height, darkThreshold](int x, int y) {
        for (int ny = std::max(0, y - 1); ny <= std::min(height - 1, y + 1); ++ny) {
            const uchar *row = lum.data() + static_cast<size_t>(ny) * width;
            for (int nx = std::max(0, x - 1); nx <= std::min(width - 1, x + 1); ++nx) {
                if (row[nx] <= darkThreshold)
                    return true;
            }
        }
        return false;
    };
    std::vector<int> labels(static_cast<size_t>(total), -1);
    std::vector<int> stack;
    stack.reserve(4096);
    QVector<uchar> keep(1, 0);
    int nextLabel = 1;
    for (int y0 = 0; y0 < height; ++y0) {
        for (int x0 = 0; x0 < width; ++x0) {
            const int start = y0 * width + x0;
            if (!light[static_cast<size_t>(start)] || labels[static_cast<size_t>(start)] != -1)
                continue;
            const int label = nextLabel++;
            keep.append(0);
            labels[static_cast<size_t>(start)] = label;
            stack.clear();
            stack.push_back(start);
            bool touchesBorder = false;
            int darkEdges = 0;
            int otherEdges = 0;
            while (!stack.empty()) {
                const int index = stack.back();
                stack.pop_back();
                const int cx = index % width;
                const int cy = index / width;
                if (cx == 0 || cy == 0 || cx + 1 == width || cy + 1 == height)
                    touchesBorder = true;
                const auto visit = [&](int nx, int ny) {
                    const int next = ny * width + nx;
                    if (light[static_cast<size_t>(next)]) {
                        if (labels[static_cast<size_t>(next)] == -1) {
                            labels[static_cast<size_t>(next)] = label;
                            stack.push_back(next);
                        }
                        return;
                    }
                    if (darkNear(nx, ny))
                        ++darkEdges;
                    else
                        ++otherEdges;
                };
                if (cx > 0)
                    visit(cx - 1, cy);
                if (cx + 1 < width)
                    visit(cx + 1, cy);
                if (cy > 0)
                    visit(cx, cy - 1);
                if (cy + 1 < height)
                    visit(cx, cy + 1);
            }
            const int nonBorder = darkEdges + otherEdges;
            if (!touchesBorder && nonBorder > 0 && darkEdges * 100 >= nonBorder * 55)
                keep[label] = 1;
        }
    }
    QImage mask(width, height, QImage::Format_Grayscale8);
    mask.fill(0);
    int ink = 0;
    for (int y = 0; y < height; ++y) {
        const uchar *row = light.data() + static_cast<size_t>(y) * width;
        uchar *out = mask.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const int index = y * width + x;
            const int label = labels[static_cast<size_t>(index)];
            if (row[x] && label >= 0 && keep[label]) {
                out[x] = 255;
                ++ink;
            }
        }
    }
    if (inkPercent)
        *inkPercent = static_cast<int>(ink * 100 / std::max(1, total));
    if (ink * 100 < total * 8 || ink * 100 > total * 45)
        return {}; // Muy poca tinta (contraformas) o demasiada (una mancha de fondo).
    // Varios trazos separados: letras, no una mancha.
    int runs = 0;
    bool inRun = false;
    for (int x = 0; x < width; ++x) {
        bool columnInk = false;
        for (int y = 0; y < height && !columnInk; ++y)
            columnInk = mask.constScanLine(y)[x] != 0;
        if (columnInk && !inRun)
            ++runs;
        inRun = columnInk;
    }
    if (runs < 3)
        return {};
    return mask;
}

/// Elimina los manchones y halos de fondo que no son letras.
///
/// En rótulos pequeños sobre ilustraciones (una marca de agua, una
/// onomatopeya sobre un fondo de color) el umbral de tinta también captura
/// brillos y degradados del fondo, aunque sean tenues. Se separan por
/// componentes conexos: se quitan los que no tienen tinta fuerte y los que
/// tocan el borde siendo anchos o planos (un glifo cortado por el borde es
/// alto y estrecho). Así el mapa de tinta conserva solo las letras y su
/// antialias inmediato.
QImage pruneBorderComponents(const QImage &coverage)
{
    const int width = coverage.width();
    const int height = coverage.height();
    if (width < 2 || height < 2)
        return coverage;

    const int count = width * height;
    std::vector<uchar> seen(static_cast<size_t>(count), 0);
    std::vector<int> stack;
    std::vector<int> component;
    stack.reserve(static_cast<size_t>(count));
    QImage result = coverage;
    for (int y = 0; y < height; ++y) {
        const uchar *row = coverage.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            const int start = y * width + x;
            if (seen[start] || row[x] < 24)
                continue;
            seen[start] = 1;
            stack.clear();
            component.clear();
            stack.push_back(start);
            int left = x;
            int right = x;
            int top = y;
            int bottom = y;
            bool hasStrongInk = false;
            while (!stack.empty()) {
                const int index = stack.back();
                stack.pop_back();
                component.push_back(index);
                const int cx = index % width;
                const int cy = index / width;
                if (coverage.constScanLine(cy)[cx] >= 96)
                    hasStrongInk = true;
                left = std::min(left, cx);
                right = std::max(right, cx);
                top = std::min(top, cy);
                bottom = std::max(bottom, cy);
                const auto visit = [&](int nx, int ny) {
                    const int next = ny * width + nx;
                    if (!seen[next] && coverage.constScanLine(ny)[nx] >= 24) {
                        seen[next] = 1;
                        stack.push_back(next);
                    }
                };
                if (cx > 0)
                    visit(cx - 1, cy);
                if (cx + 1 < width)
                    visit(cx + 1, cy);
                if (cy > 0)
                    visit(cx, cy - 1);
                if (cy + 1 < height)
                    visit(cx, cy + 1);
            }
            const bool touchesBorder = left == 0 || top == 0 || right == width - 1
                                       || bottom == height - 1;
            const int boxWidth = right - left + 1;
            const int boxHeight = bottom - top + 1;
            const bool looksLikeGlyph = boxHeight * 100 >= height * 45
                                        && boxHeight * 100 < height * 92
                                        && boxWidth <= boxHeight * 115 / 100;
            if (hasStrongInk && (!touchesBorder || looksLikeGlyph))
                continue;
            for (int index : component)
                result.scanLine(index / width)[index % width] = 0;
        }
    }
    return result;
}

/// Recorta al trazo, normaliza la altura y conserva la proporción.
///
/// Estirar la muestra a un marco fijo (lo que hacía el comparador anterior)
/// borra la diferencia entre letras anchas y estrechas; aquí solo se escala.
InkShape shapeFromCoverage(const QImage &coverage, int targetHeight, bool thinInk = false)
{
    InkShape shape;
    if (coverage.isNull())
        return shape;

    const int width = coverage.width();
    const int height = coverage.height();
    int left = width;
    int top = height;
    int right = -1;
    int bottom = -1;
    double inkSum = 0.0;
    for (int y = 0; y < height; ++y) {
        const uchar *row = coverage.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            if (row[x] < 96)
                continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
            inkSum += row[x] / 255.0;
        }
    }
    if (right < left || bottom < top)
        return shape;

    const QRect box(QPoint(left, top), QPoint(right, bottom));
    // Un trazo vertical fino (ㅣ, ㅏ, una barra de kanji o de kana) puede medir
    // un píxel de ancho y sigue siendo una forma válida del glifo. En latín se
    // mantiene el mínimo de 2 px para no cambiar la calibración ya medida.
    if (box.width() < (thinInk ? 1 : 2) || box.height() < 3)
        return shape;

    const QImage cropped = coverage.copy(box);
    shape.nativeHeight = cropped.height();
    shape.aspect = static_cast<double>(cropped.width()) / cropped.height();
    shape.density = inkSum / (static_cast<double>(cropped.width()) * cropped.height());
    if (shape.density < 0.02)
        return shape;

    const int scaledWidth = std::max(2, qRound(targetHeight * shape.aspect));
    shape.coverage = cropped.scaled(scaledWidth, targetHeight, Qt::IgnoreAspectRatio,
                                    Qt::SmoothTransformation);
    shape.soft = shape.coverage;
    soften(shape.soft);
    shape.valid = true;
    return shape;
}

/// Adelgaza la tinta `radius` píxeles por cada lado.
///
/// Muchas fuentes de la página llevan un contorno añadido con un editor: la
/// letra real está dentro y el borde engorda el trazo y une letras vecinas.
/// Un filtro de mínimo separa ambas capas: el interior de la letra se conserva
/// y el contorno desaparece. Se aplica como variante alternativa; el recorte
/// original se sigue comparando tal cual.
QImage erodeInk(const QImage &coverage, int radius)
{
    if (coverage.isNull() || radius <= 0)
        return coverage;
    const int width = coverage.width();
    const int height = coverage.height();
    // Erosión binaria en dos pasadas: un píxel sigue siendo tinta si todo su
    // entorno lo es. El valor de cobertura original se conserva donde queda
    // tinta, para no adelgazar además los bordes suaves del trazo.
    QImage horizontal(width, height, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        const uchar *row = coverage.constScanLine(y);
        uchar *dst = horizontal.scanLine(y);
        for (int x = 0; x < width; ++x) {
            bool ink = true;
            for (int k = std::max(0, x - radius); k <= std::min(width - 1, x + radius); ++k) {
                if (row[k] < 128) {
                    ink = false;
                    break;
                }
            }
            dst[x] = ink ? 255 : 0;
        }
    }
    QImage out(width, height, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        const uchar *row = coverage.constScanLine(y);
        uchar *dst = out.scanLine(y);
        for (int x = 0; x < width; ++x) {
            bool ink = true;
            for (int k = std::max(0, y - radius); k <= std::min(height - 1, y + radius); ++k) {
                if (horizontal.constScanLine(k)[x] < 128) {
                    ink = false;
                    break;
                }
            }
            dst[x] = ink ? row[x] : 0;
        }
    }
    return out;
}

/// Suaviza el mapa con una pasada [1 2 1]/4.
///
/// Da tolerancia de aproximadamente un píxel sin engordar el trazo ni perder
/// rasgos: comparar cubiertas suavizadas es mucho más estricto que contar
/// aciertos binarios con vecindad de 1 px.
void soften(QImage &image)
{
    if (image.isNull())
        return;
    const int width = image.width();
    const int height = image.height();
    QImage out(width, height, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        const uchar *row = image.constScanLine(y);
        const uchar *above = image.constScanLine(std::max(0, y - 1));
        const uchar *below = image.constScanLine(std::min(height - 1, y + 1));
        uchar *dst = out.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const int xl = std::max(0, x - 1);
            const int xr = std::min(width - 1, x + 1);
            const int sum = row[xl] + 2 * row[x] + row[xr]
                          + above[xl] + 2 * above[x] + above[xr]
                          + below[xl] + 2 * below[x] + below[xr];
            dst[x] = static_cast<uchar>(sum / 16);
        }
    }
    image = out;
}

double shapeCorrelation(const QImage &a, const QImage &b, int maxShift,
                        bool matchWidth);

/// Puntuación guiada por los glifos del candidato: cada caja de glifo del
/// candidato delimita una banda vertical que se recorta en el recorte objetivo
/// proporcionalmente, y se correlaciona la forma de esa banda. El promedio
/// ponderado por el ancho de cada glifo es la nota. Los glifos anchos (más
/// información) pesan más (confianza por glifo).
double glyphGuidedScore(const QImage &targetCoverage, const QImage &candidateCoverage,
                        const QVector<QRect> &glyphBoxes, const QSize &renderedSize)
{
    if (targetCoverage.isNull() || candidateCoverage.isNull() || glyphBoxes.isEmpty())
        return -1.0;
    if (targetCoverage.height() != candidateCoverage.height())
        return -1.0;
    const int H = candidateCoverage.height();
    const double sx = static_cast<double>(candidateCoverage.width()) / std::max(1, renderedSize.width());
    const double sy = static_cast<double>(H) / std::max(1, renderedSize.height());
    double totalWeight = 0.0;
    double weighted = 0.0;
    for (const QRect &box : glyphBoxes) {
        int x0 = static_cast<int>(std::floor(box.left() * sx));
        int x1 = static_cast<int>(std::ceil((box.right() + 1) * sx));
        x0 = std::clamp(x0, 0, candidateCoverage.width() - 1);
        x1 = std::clamp(x1, x0 + 1, candidateCoverage.width());
        const int w = x1 - x0;
        if (w < 2)
            continue;
        // banda proporcional en el recorte objetivo
        const double ratio0 = static_cast<double>(x0) / candidateCoverage.width();
        const double ratio1 = static_cast<double>(x1) / candidateCoverage.width();
        const int tx0 = std::clamp(static_cast<int>(std::floor(ratio0 * targetCoverage.width())), 0, targetCoverage.width() - 1);
        const int tx1 = std::clamp(static_cast<int>(std::ceil(ratio1 * targetCoverage.width())), tx0 + 1, targetCoverage.width());
        if (tx1 - tx0 < 2)
            continue;
        QImage cStrip = candidateCoverage.copy(x0, 0, w, H);
        QImage tStrip = targetCoverage.copy(tx0, 0, tx1 - tx0, H);
        // igualar anchos para correlar forma de glifo
        double s = shapeCorrelation(cStrip, tStrip, 2, true);
        if (s < 0.0)
            s = 0.0;
        const double weight = static_cast<double>(w);
        weighted += s * weight;
        totalWeight += weight;
    }
    if (totalWeight <= 0.0)
        return -1.0;
    return weighted / totalWeight;
}

/// Correlación de Pearson entre dos mapas, probando desplazamientos
/// horizontales pequeños.
///
/// Vale 1 solo si la distribución de tinta coincide; una fuente con letras
/// más anchas, más finas o con otra estructura baja. El lienzo común es el
/// ancho mayor, así que una diferencia de proporción también penaliza. Con
/// `matchWidth` las dos formas se recorren sobre un lienzo común igualando su
/// ancho: un rótulo estirado o comprimido en el montaje se compara por la
/// forma de sus letras y no por su proporción.
double shapeCorrelation(const QImage &a, const QImage &b, int maxShift = -1,
                        bool matchWidth = false)
{
    if (a.isNull() || b.isNull() || a.height() != b.height())
        return 0.0;

    const int height = a.height();
    double best = 0.0;
    // En una línea larga, una diferencia mínima de espaciado entre letras
    // desplaza varios píxeles el centro de la forma. El margen crece con el
    // ancho (hasta 8 px a 32 px de alto), no con el tamaño del glifo.
    if (maxShift < 0)
        maxShift = std::clamp(std::max(a.width(), b.width()) / 64, 3, 8);
    const int verticalShift = std::min(2, height / 8);
    const int canvasWidth = matchWidth ? std::max(a.width(), b.width()) : 0;
    // Mapa de columna del lienzo común a cada forma: se calcula una vez y se
    // reutiliza en todos los desplazamientos.
    std::vector<int> mapA;
    std::vector<int> mapB;
    if (matchWidth) {
        mapA.resize(static_cast<size_t>(canvasWidth));
        mapB.resize(static_cast<size_t>(canvasWidth));
        for (int x = 0; x < canvasWidth; ++x) {
            mapA[x] = std::min(a.width() - 1,
                static_cast<int>((static_cast<long long>(x) * a.width()) / canvasWidth));
            mapB[x] = std::min(b.width() - 1,
                static_cast<int>((static_cast<long long>(x) * b.width()) / canvasWidth));
        }
    }
    // La media y la desviación se calculan dentro del mismo solape que el
    // producto: antes se restaban medias de todo el lienzo a una suma que
    // solo cubría el solape, y la correlación salía negativa (0) aunque las
    // dos formas fueran casi iguales.
    for (int dy = -verticalShift; dy <= verticalShift; ++dy) {
        for (int shift = -maxShift; shift <= maxShift; ++shift) {
            double sumA = 0.0;
            double sumB = 0.0;
            double squaresA = 0.0;
            double squaresB = 0.0;
            double dot = 0.0;
            qint64 count = 0;
            for (int y = 0; y < height; ++y) {
                const int sourceY = y - dy;
                if (sourceY < 0 || sourceY >= b.height())
                    continue;
                const uchar *rowA = a.constScanLine(y);
                const uchar *rowB = b.constScanLine(sourceY);
                const int from = std::max(0, -shift);
                const int to = matchWidth ? canvasWidth - std::max(0, shift)
                                          : std::min(a.width(), b.width() - shift);
                for (int x = from; x < to; ++x) {
                    double valueA = 0.0;
                    double valueB = 0.0;
                    if (matchWidth) {
                        valueA = rowA[mapA[x]];
                        valueB = rowB[mapB[x + shift]];
                    } else {
                        valueA = rowA[x];
                        valueB = rowB[x + shift];
                    }
                    sumA += valueA;
                    sumB += valueB;
                    squaresA += valueA * valueA;
                    squaresB += valueB * valueB;
                    dot += valueA * valueB;
                    ++count;
                }
            }
            if (count < 8)
                continue;
            const double n = static_cast<double>(count);
            const double varianceA = squaresA - sumA * sumA / n;
            const double varianceB = squaresB - sumB * sumB / n;
            if (varianceA <= 1e-9 || varianceB <= 1e-9) {
                // Un trazo vertical fino (ㅣ, ㅏ, una barra de kanji) se
                // normaliza a una columna plana: no tiene varianza y la
                // correlación no está definida. Dos trazos planos son la
                // misma forma; uno plano contra otro con relieve no lo es.
                if (varianceA <= 1e-9 && varianceB <= 1e-9)
                    best = 1.0;
                continue;
            }
            const double correlation =
                (dot - sumA * sumB / n) / std::sqrt(varianceA * varianceB);
            best = std::max(best, correlation);
        }
    }
    return std::clamp(best, 0.0, 1.0);
}

/// Similitud de forma entre dos muestras ya normalizadas.
///
/// La correlación mide dónde está la tinta; la proporción y la densidad
/// separan letras que se solapan mucho pero no son la misma (una «m» contra
/// «rn», una negrita contra una redonda).
double compareShapes(const InkShape &a, const InkShape &b, bool relaxed = false)
{
    if (!a.valid || !b.valid)
        return 0.0;
    // Un rótulo puede estar estirado o comprimido en el montaje (o salir de
    // una página reescalada). Hasta un 35 % de diferencia de proporción se
    // compara igualando el ancho: la forma de las letras sigue mandando y la
    // proporción solo resta un poco. Más allá, la diferencia de proporción es
    // prueba de que no es la misma fuente.
    const double aspectLog = std::abs(std::log(a.aspect / b.aspect));
    constexpr double kStretchLogTolerance = 0.301; // ln(1.35)
    const bool stretchTolerant = aspectLog <= kStretchLogTolerance;
    double correlation = shapeCorrelation(a.soft, b.soft, -1, stretchTolerant);
    const double aspectAgreement = stretchTolerant
        ? std::exp((relaxed ? -0.15 : -0.20) * aspectLog)
        : std::exp((relaxed ? -0.6 : -0.8) * aspectLog);
    const double densityAgreement = std::exp((relaxed ? -0.35 : -0.5) * std::abs(std::log(a.density / b.density)));
    if (correlation <= 0.0 && (a.coverage.width() <= 3 || b.coverage.width() <= 3)) {
        // Un trazo de 1-2 px normalizado no deja un mapa con el que correlacionar
        // (una barra vertical es una columna plana). Se compara como barra: la
        // proporción y la densidad ya están en los factores de abajo.
        correlation = 0.70;
    }
    return correlation * std::sqrt(aspectAgreement * densityAgreement);
}

/// Un tramo horizontal de tinta, con extremos inclusivos.
struct InkRun {
    int start = 0;
    int end = 0;
};

/// Tramos de columnas con tinta separados por al menos `minimumGap` columnas.
///
/// `inkLevel` exige una cobertura clara: el gris tenue de compresión o de
/// antialias entre letras no debe unirlas en un solo tramo.
QVector<InkRun> inkRuns(const QImage &coverage, int minimumGap, int inkLevel = 170)
{
    QVector<InkRun> runs;
    if (coverage.isNull())
        return runs;

    const int width = coverage.width();
    const int height = coverage.height();
    std::vector<uchar> ink(static_cast<size_t>(width), 0);
    for (int x = 0; x < width; ++x) {
        for (int y = 0; y < height; ++y) {
            if (coverage.constScanLine(y)[x] >= inkLevel) {
                ink[x] = 1;
                break;
            }
        }
    }

    int index = 0;
    while (index < width) {
        while (index < width && !ink[index])
            ++index;
        if (index >= width)
            break;
        const int start = index;
        int lastInk = index;
        int blank = 0;
        while (index < width) {
            if (ink[index]) {
                lastInk = index;
                blank = 0;
            } else if (++blank >= minimumGap) {
                break;
            }
            ++index;
        }
        runs.append({start, lastInk});
    }
    return runs;
}

/// Divide un tramo de tinta conectado (sin huecos entre letras) en
/// `targetCount` tramos. Primero intenta valles de densidad; si no hay
/// suficientes, reparte por masa de tinta para que cada tramo tenga una
/// cantidad parecida de tinta. Esto da segmentos útiles cuando las letras
/// están unidas (script/brush).
QVector<InkRun> splitConnectedRun(const QImage &coverage, const InkRun &run,
                                  int targetCount, int inkLevel)
{
    QVector<InkRun> result;
    if (targetCount <= 1 || run.end <= run.start) {
        result.append(run);
        return result;
    }
    const int width = coverage.width();
    const int height = coverage.height();

    QVector<int> density(width, 0);
    long total = 0;
    for (int x = run.start; x <= run.end && x < width; ++x) {
        int c = 0;
        for (int y = 0; y < height; ++y) {
            if (coverage.constScanLine(y)[x] >= inkLevel)
                ++c;
        }
        density[x] = c;
        total += c;
    }

    const int span = run.end - run.start + 1;
    const double avg = total > 0 ? double(total) / double(span) : 0.0;

    QVector<int> splits;

    // 1) Valles profundos reales (buen indicador de unión entre letras).
    struct Valley { int x; int density; };
    QVector<Valley> valleys;
    for (int x = run.start + 2; x < run.end - 1 && x + 1 < width; ++x) {
        if (density[x] <= density[x - 1] && density[x] <= density[x + 1]) {
            valleys.append({x, density[x]});
        }
    }
    std::sort(valleys.begin(), valleys.end(),
              [](const Valley &a, const Valley &b) { return a.density < b.density; });

    const int minSep = std::max(3, span / (targetCount * 2));
    for (const Valley &v : valleys) {
        if (static_cast<int>(splits.size()) >= targetCount - 1)
            break;
        if (v.density > avg * 0.55)
            continue; // solo valles claros
        bool ok = true;
        for (int s : splits) {
            if (std::abs(s - v.x) < minSep) { ok = false; break; }
        }
        if (ok)
            splits.append(v.x);
    }

    // 2) Resto: reparto por ancho uniforme (mismo para objetivo y candidato).
    // Esto mantiene la correspondencia posicional aunque no haya huecos.
    if (static_cast<int>(splits.size()) < targetCount - 1) {
        splits.clear();
        for (int k = 1; k < targetCount; ++k)
            splits.append(run.start + (span * k) / targetCount);
    }
    std::sort(splits.begin(), splits.end());

    int cur = run.start;
    for (int sp : splits) {
        if (sp <= cur)
            continue;
        result.append({cur, sp - 1});
        cur = sp;
    }
    if (cur <= run.end)
        result.append({cur, run.end});

    if (result.size() < 2) {
        result.clear();
        result.append(run);
    }
    return result;
}

/// Medidas globales de una muestra, no de cada trazo.
///
/// `slant` es la tangente de la inclinación de la línea (cuánto se desplaza la
/// tinta hacia la derecha al subir), `weight` la tinta media dentro de las
/// cajas de los trazos y las dos irregularidades comparan cada letra con la
/// mediana de la muestra.
double median(QVector<double> values)
{
    if (values.isEmpty())
        return 0.0;
    const int middle = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + middle, values.end());
    const double upper = values.at(middle);
    if (values.size() % 2 == 1)
        return upper;
    std::nth_element(values.begin(), values.begin() + middle - 1, values.end());
    return (values.at(middle - 1) + upper) / 2.0;
}

/// Inclinación de la línea, como tangente del ángulo.
///
/// Se compara el centro de tinta de la mitad superior con el de la inferior:
/// en una muestra inclinada la parte alta se desplaza a la derecha de forma
/// proporcional a la altura. El regresionar fila por fila daba valores
/// absurdos, porque las filas extremas las ocupan unas pocas letras.
double slantFromCoverage(const QImage &coverage)
{
    if (coverage.isNull())
        return 0.0;
    int top = coverage.height();
    int bottom = -1;
    for (int y = 0; y < coverage.height(); ++y) {
        const uchar *row = coverage.constScanLine(y);
        for (int x = 0; x < coverage.width(); ++x) {
            if (row[x] < 96)
                continue;
            top = std::min(top, y);
            bottom = std::max(bottom, y);
            break;
        }
    }
    if (bottom - top < 6)
        return 0.0;
    const int middle = (top + bottom) / 2;

    auto centreOf = [&coverage](int from, int to) {
        double mass = 0.0;
        double momentX = 0.0;
        double momentY = 0.0;
        for (int y = from; y <= to; ++y) {
            const uchar *row = coverage.constScanLine(y);
            for (int x = 0; x < coverage.width(); ++x) {
                mass += row[x];
                momentX += row[x] * x;
                momentY += row[x] * y;
            }
        }
        return std::pair<double, double>(momentX / std::max(1.0, mass), momentY / std::max(1.0, mass));
    };
    const auto upper = centreOf(top, middle);
    const auto lower = centreOf(middle + 1, bottom);
    const double deltaY = lower.second - upper.second;
    // En una línea muy ancha y baja el centro de tinta se mueve por la
    // distribución de las letras, no por la inclinación: la medida sale
    // absurda (tangentes de 1,5). Ahí no se informa inclinación; el filtro no
    // debe descartar itálicas reales por un dato que no es fiable.
    if (deltaY < std::max(1.0, coverage.height() * 0.15))
        return 0.0;
    const double slant = (upper.first - lower.first) / deltaY;
    if (std::abs(slant) > 1.0)
        return 0.0;
    return slant;
}

/// Muestras de un bloque: la línea completa y cada trazo separado.
///
/// No se exige que el número de trazos coincida con el de caracteres: dos
/// letras pueden tocarse y un punto puede separarse. La correspondencia entre
/// ambos lados se resuelve después por alineamiento en orden.
struct TextStats {
    double slant = 0.0;
    double weight = 0.0;
    bool valid = false;
};

struct TextShapes {
    InkShape line;
    QVector<InkShape> runs;
    TextStats stats;
    /// Complejidad del contorno (píxeles de borde / carácter): proxy de
    /// nodos de trazo, comparable entre recorte y candidato.
    double contourNodes = 0.0;
    bool splitFromConnected = false;
};

/// Caja real de tinta de un tramo: la base de cada letra solo se puede medir
/// si se conoce su altura, no la de la banda completa del recorte.
QRect inkBox(const QImage &coverage, int start, int end)
{
    int left = end;
    int right = start;
    int top = coverage.height();
    int bottom = -1;
    for (int x = start; x <= end && x < coverage.width(); ++x) {
        for (int y = 0; y < coverage.height(); ++y) {
            if (coverage.constScanLine(y)[x] < 96)
                continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    }
    if (right < left || bottom < top)
        return {};
    return QRect(QPoint(left, top), QPoint(right, bottom));
}

/// Grosor e inclinación: los dos atributos que un rótulo puede compartir con
/// su sustituto cuando la forma exacta ya no se distingue a 20 px.
TextStats measureText(const QImage &coverage, const QVector<QRect> &boxes,
                      const QVector<InkShape> &shapes)
{
    TextStats stats;
    if (boxes.size() < 2 || boxes.size() != shapes.size())
        return stats;

    double ink = 0.0;
    double area = 0.0;
    for (int index = 0; index < boxes.size(); ++index) {
        const QRect &box = boxes.at(index);
        const double boxArea = static_cast<double>(box.width()) * box.height();
        ink += shapes.at(index).density * boxArea;
        area += boxArea;
    }
    if (area <= 0.0)
        return stats;

    stats.weight = ink / area;
    stats.slant = slantFromCoverage(coverage);
    stats.valid = true;
    return stats;
}

/// Deja un solo renglón: la banda de tinta que cruza el centro del recorte.
///
/// Las cajas del OCR de dos renglones seguidos se solapan; el recorte de la
/// segunda línea arrastra la parte baja de la primera y la comparación mide
/// dos textos a la vez. Se elige la banda que contiene el centro (la caja está
/// centrada en su línea) y, si el centro cae en un hueco, la de más tinta.
QImage trimToDominantLine(const QImage &coverage)
{
    if (coverage.isNull())
        return coverage;
    const int width = coverage.width();
    const int height = coverage.height();
    if (height <= 3)
        return coverage;

    QVector<int> ink(height, 0);
    for (int y = 0; y < height; ++y) {
        const uchar *row = coverage.constScanLine(y);
        int count = 0;
        for (int x = 0; x < width; ++x)
            count += row[x] >= 96 ? 1 : 0;
        ink[y] = count;
    }

    // Una fila con muy poca tinta es ruido de fondo, no texto: así una foto
    // oscura detrás de la letra no impide separar dos renglones.
    int maxInk = 1;
    for (int value : ink)
        maxInk = std::max(maxInk, value);
    // Umbral bajo: el rabo de una sola «p» o la cola de una «y» tiene muy poca
    // tinta por fila y con un corte alto se perdía, cambiando la proporción de
    // la línea. El ruido de fondo ya quedó fuera en coverageFromImage.
    const int rowFloor = std::max(1, maxInk / 150);
    // Huecos de pocas filas (punto de la i, acentos) no separan renglones.
    const int gap = std::max(1, height / 20);
    struct Band {
        int top = 0;
        int bottom = 0;
        qint64 mass = 0;
    };
    QVector<Band> bands;
    int top = -1;
    int empty = 0;
    for (int y = 0; y < height; ++y) {
        if (ink[y] >= rowFloor) {
            if (top < 0)
                top = y;
            empty = 0;
        } else if (top >= 0 && ++empty > gap) {
            Band band;
            band.top = top;
            band.bottom = y - empty;
            for (int k = band.top; k <= band.bottom; ++k)
                band.mass += ink[k];
            bands.append(band);
            top = -1;
            empty = 0;
        }
    }
    if (top >= 0) {
        Band band;
        band.top = top;
        band.bottom = height - 1 - empty;
        for (int k = band.top; k <= band.bottom; ++k)
            band.mass += ink[k];
        bands.append(band);
    }
    if (bands.isEmpty())
        return coverage;
    // Una sola banda que ya llena el recorte es un renglón limpio: podarlo al
    // trazo cambiaría su alto real y bajaría la nota de un recorte que ya
    // estaba bien. Solo se poda si hay varias bandas (dos renglones solapados)
    // o si sobra mucho margen alrededor del texto.
    if (bands.size() == 1) {
        const int bandHeight = bands.first().bottom - bands.first().top + 1;
        if (bandHeight * 5 >= height * 4)
            return coverage;
    }
    if (qEnvironmentVariableIsSet("ET_FONT_DEBUG")) {
        if (height <= 40) {
            fprintf(stdout, "FILAS h=%d floor=%d:", height, rowFloor);
            for (int y = 0; y < height; ++y)
                fprintf(stdout, " %d", ink[y]);
            fprintf(stdout, "\n");
        }
        fprintf(stdout, "BANDAS h=%d:", height);
        for (const Band &band : bands)
            fprintf(stdout, " [%d..%d m=%lld]", band.top, band.bottom,
                    static_cast<long long>(band.mass));
        fprintf(stdout, "\n");
    }

    const int middle = height / 2;
    const Band *chosen = nullptr;
    for (const Band &band : bands) {
        if (middle >= band.top && middle <= band.bottom) {
            chosen = &band;
            break;
        }
    }
    if (!chosen) {
        chosen = &bands.first();
        for (const Band &band : bands) {
            if (band.mass > chosen->mass)
                chosen = &band;
        }
    }
    if (chosen->top <= 0 && chosen->bottom >= height - 1)
        return coverage;
    return coverage.copy(0, chosen->top, width, chosen->bottom - chosen->top + 1);
}

/// `trimLine` solo se usa con el recorte de la imagen: los renders de las
/// candidatas se miden enteros, porque podarles el alto cambiaría la forma que
/// se compara y la nota dependería del recorte, no de la fuente.
TextShapes analyzeCoverage(const QImage &coverage, int glyphHeight, bool trimLine = false,
                           int inkLevel = 170, bool thinInk = false, int letterCount = 0)
{
    TextShapes shapes;
    const QImage lineCoverage = trimLine ? trimToDominantLine(coverage) : coverage;
    shapes.line = shapeFromCoverage(lineCoverage, kLineHeight);
    if (!shapes.line.valid)
        return shapes;

    QVector<QRect> boxes;
    QVector<InkRun> runs = inkRuns(lineCoverage, 1, inkLevel);
    // Texto conectado (un solo tramo de tinta, sin huecos entre letras): se
    // divide por valles de densidad de tinta para obtener un tramo por letra,
    // de modo que el comparador puntúe glifos individuales en lugar de la
    // línea completa.
    if (runs.size() == 1 && letterCount > 1) {
        runs = splitConnectedRun(lineCoverage, runs.first(), letterCount, inkLevel);
        shapes.splitFromConnected = runs.size() > 1;
    }
    for (const InkRun &run : runs)
    {
        const QRect box = inkBox(lineCoverage, run.start, run.end);
        if (box.isEmpty())
            continue;
        const InkShape glyph = shapeFromCoverage(lineCoverage.copy(box), glyphHeight, thinInk);
        if (!glyph.valid)
            continue;
        shapes.runs.append(glyph);
        boxes.append(box);
    }
    shapes.stats = measureText(lineCoverage, boxes, shapes.runs);
    shapes.contourNodes = boundaryComplexity(lineCoverage, std::max(1, letterCount));
    // Rótulos con letras pegadas (un solo tramo de tinta) no tienen cajas de
    // glifo con las que medir grosor e inclinación. Se miden sobre la línea
    // completa: así el filtro de grosor puede separar una manuscrita fina de
    // un rótulo de trazo grueso en lugar de dejar pasar cualquier estilo.
    if (!shapes.stats.valid && shapes.line.valid) {
        shapes.stats.weight = shapes.line.density;
        shapes.stats.slant = slantFromCoverage(lineCoverage);
        shapes.stats.valid = true;
    }
    return shapes;
}

/// Alineamiento en orden entre los trazos de un recorte y los de un render.
///
/// Compara el i-ésimo trazo con el j-ésimo solo si el orden se conserva, y
/// permite saltar trazos de cualquiera de los dos lados: así un punto unido a
/// una letra o una letra partida no desplazan toda la comparación. La
/// puntuación es la similitud media por trazo, penalizando los saltos.
double alignRuns(const QVector<InkShape> &a, const QVector<InkShape> &b, bool relaxed = false)
{
    const int n = a.size();
    const int m = b.size();
    if (n < 2 || m < 2)
        return -1.0;

    constexpr double kGapPenalty = -0.30;
    std::vector<std::vector<double>> table(
        static_cast<size_t>(n) + 1, std::vector<double>(static_cast<size_t>(m) + 1, -1e9));
    table[0][0] = 0.0;
    for (int i = 0; i <= n; ++i) {
        for (int j = 0; j <= m; ++j) {
            if (i == 0 && j == 0)
                continue;
            double best = -1e9;
            if (i > 0 && j > 0) {
                // La correspondencia solo se busca cerca de la posición
                // proporcional: dos textos del mismo largo no pueden tener el
                // trazo 3 junto al 12.
                const double expected = static_cast<double>(j) * n / m;
                if (std::abs(expected - i) < 4.0)
                    best = table[i - 1][j - 1] + compareShapes(a.at(i - 1), b.at(j - 1), relaxed);
            }
            if (i > 0)
                best = std::max(best, table[i - 1][j] + kGapPenalty);
            if (j > 0)
                best = std::max(best, table[i][j - 1] + kGapPenalty);
            table[i][j] = best;
        }
    }
    if (table[n][m] <= -1e8)
        return -1.0;
    return std::clamp(table[n][m] / std::max(n, m), 0.0, 1.0);
}

/// Fuentes de iconos: dibujan pictogramas aunque respondan a las letras y su
/// «proporción de texto» parece válida, así que hay que excluirlas a mano.
bool isIconFamily(const QString &family)
{
    static const QSet<QString> icons = {
        QStringLiteral("segoe mdl2 assets"),
        QStringLiteral("segoe fluent icons"),
        QStringLiteral("hololens mdl2 assets"),
        QStringLiteral("segoe ui emoji"),
        QStringLiteral("segoe ui symbol"),
        QStringLiteral("wingdings"),
        QStringLiteral("wingdings 2"),
        QStringLiteral("wingdings 3"),
        QStringLiteral("webdings"),
        QStringLiteral("marlett"),
        QStringLiteral("symbol"),
        QStringLiteral("bookshelf symbol 7"),
    };
    const QString normalized = family.trimmed().toLower();
    if (icons.contains(normalized))
        return true;
    // Algunas fuentes de pictogramas que se hacen pasar por letras (lengua de
    // signos, dingbats, emojis) dibujan manos o símbolos en lugar de glifos y
    // a pequeño tamaño pueden colarse en la comparación de forma.
    static const QStringList fragments = {
        QStringLiteral("signlanguage"), QStringLiteral("sign language"),
        QStringLiteral("dingbat"),       QStringLiteral("wingding"),
        QStringLiteral("webding"),        QStringLiteral("emoji"),
        QStringLiteral("material icons"), QStringLiteral("font awesome"),
        QStringLiteral("icomoon"),        QStringLiteral("symbola"),
    };
    for (const QString &fragment : fragments) {
        if (normalized.contains(fragment))
            return true;
    }
    return false;
}

/// Familias genéricas de Qt. No son una tipografía instalada: QFont las
/// resuelve a la fuente por defecto. En Windows «SansSerif» es además la fuente
/// de mapa de bits de MS Sans Serif; al dibujarla Qt usa otra fuente, así que su
/// forma copia la del sistema y puntúa alto sin ser una candidata real.
bool isGenericFamily(const QString &family)
{
    static const QSet<QString> generic = {
        QStringLiteral("sansserif"), QStringLiteral("serif"),
        QStringLiteral("monospace"), QStringLiteral("cursive"),
        QStringLiteral("fantasy"),   QStringLiteral("system"),
    };
    return generic.contains(family.trimmed().toLower());
}

/// Familias nombradas en ET_FONT_PROBE, para diagnóstico.
bool probedFamily(const QString &family)
{
    static const QStringList list = [] {
        return QString::fromLocal8Bit(qgetenv("ET_FONT_PROBE"))
            .split(QLatin1Char(';'), Qt::SkipEmptyParts);
    }();
    return list.contains(family);
}

/// Forma del contorno: cuántos nodos lo definen y cuánto mide.
///
/// Una fuente trazada a mano se dibuja con muchos puntos de control para el
/// recorrido que tiene; una grotesca constructiva usa pocos. Normalizar por
/// longitud evita que los serifs, que alargan el contorno, parezcan manos.
struct OutlineStats {
    int nodes = 0;
    double length = 0.0;
};

OutlineStats outlineStats(const QString &family, const QString &style, const QString &text)
{
    QFont font = QFontDatabase::font(family, style, 12);
    font.setPixelSize(96);
    QPainterPath path;
    path.addText(0, 0, font, text);

    OutlineStats stats;
    stats.nodes = path.elementCount();
    QPointF previous;
    for (int index = 0; index < stats.nodes; ++index) {
        const QPainterPath::Element element = path.elementAt(index);
        const QPointF point(element.x, element.y);
        if (element.type != QPainterPath::MoveToElement)
            stats.length += std::hypot(point.x() - previous.x(), point.y() - previous.y());
        previous = point;
    }
    return stats;
}

/// Reparte un rango de trabajo entre varios hilos.
///
/// El comparador mide estilos independientes entre sí, así que el reparto no
/// cambia el resultado: cada índice escribe su propio hueco. Se limita a cuatro
/// hilos porque el hilo de la interfaz ya repinta y no conviene saturar el
/// equipo en un portátil.
template <typename Fn>
void parallelFor(size_t count, Fn work)
{
    if (count < 32)
        return work(size_t(0), count);
    const unsigned hardware = std::thread::hardware_concurrency();
    const size_t workers = std::clamp<size_t>(hardware > 0 ? hardware : 1, 1, 8);
    if (workers == 1)
        return work(size_t(0), count);

    const size_t chunk = (count + workers - 1) / workers;
    std::vector<std::thread> pool;
    pool.reserve(workers - 1);
    for (size_t worker = 1; worker < workers; ++worker) {
        const size_t begin = std::min(count, worker * chunk);
        const size_t end = std::min(count, begin + chunk);
        if (begin >= end)
            break;
        pool.emplace_back(work, begin, end);
    }
    work(size_t(0), std::min(count, chunk));
    for (std::thread &thread : pool)
        thread.join();
}

/// ¿El texto usa escritura china, japonesa o coreana?
///
/// Incluye kana, ideogramas, hangul, jamo y signos de ancho completo. En esas
/// escrituras no sirve el filtro de clase pensado para latín (rotulación a mano
/// frente a grotesca) ni la estimación de inclinación por centro de tinta.
bool usesCjkScript(const QString &text)
{
    for (uint codePoint : text.toUcs4()) {
        if ((codePoint >= 0x1100 && codePoint <= 0x11FF)      // jamo coreano
            || (codePoint >= 0x2E80 && codePoint <= 0x9FFF)   // kana, hangul, CJK
            || (codePoint >= 0xA960 && codePoint <= 0xA97F)
            || (codePoint >= 0xAC00 && codePoint <= 0xD7FF)   // sílabas hangul
            || (codePoint >= 0xF900 && codePoint <= 0xFAFF)   // ideogramas compat.
            || (codePoint >= 0xFE30 && codePoint <= 0xFE4F)
            || (codePoint >= 0xFF00 && codePoint <= 0xFFEF)   // ancho completo
            || (codePoint >= 0x20000 && codePoint <= 0x2FA1F))
            return true;
    }
    return false;
}

/// ¿La fuente contiene de verdad todos los caracteres del texto?
///
/// QFontMetricsF::inFont devuelve true para letras CJK aunque la fuente no las
/// tenga: Windows las resuelve enlazando otra fuente. Eso dejaba pasar cientos
/// de fuentes latinas que luego se rasterizaban con una fuente sustituta y
/// tardaban minutos. QRawFont consulta la fuente real.
bool fontHasGlyphs(const QFont &font, const QVector<uint> &codePoints,
                   const QString &uniqueChars)
{
    const QRawFont raw = QRawFont::fromFont(font);
    if (raw.isValid()) {
        for (uint codePoint : codePoints) {
            if (!raw.supportsCharacter(codePoint))
                return false;
        }
        return true;
    }
    const QFontMetricsF metrics(font);
    for (const QChar ch : uniqueChars) {
        if (!metrics.inFont(ch))
            return false;
    }
    return true;
}

/// Columna vertical girada en sentido antihorario: lo que se lee de arriba
/// abajo queda de izquierda a derecha, con los glifos en el mismo giro que la
/// candidata. Se usa el mismo giro en el recorte y en el render.
QImage rotateForVertical(const QImage &image)
{
    return image.transformed(QTransform().rotate(-90));
}

/// Rasteriza el texto con una fuente del sistema a una altura de tinta dada.
/// En vertical dibuja la columna real (glifos upright apilados de arriba abajo)
/// y la gira en el mismo sentido que el recorte.
struct RenderedCandidate {
    QImage image;
    QVector<QRect> glyphBoxes; // cajas por carácter visible, en coordenadas de la imagen
};

RenderedCandidate renderCandidateWithGlyphs(const QString &family, const QString &style,
                                            const QString &text, int inkHeight,
                                            bool vertical = false)
{
    QFont font = QFontDatabase::font(family, style, 12);
    // Renderizar en grande y reducir después reduce el ruido del hinting: la
    // forma comparada es la de la fuente, no la de un tamaño concreto.
    font.setStyleStrategy(QFont::PreferAntialias);
    font.setHintingPreference(QFont::PreferNoHinting);
    font.setPixelSize(160);

    if (vertical) {
        // En una columna vertical la altura de tinta que se mide es el ancho de
        // los glifos (la columna girada es un renglón horizontal): se escala la
        // fuente para que el glifo más ancho mida `inkHeight`.
        const QFontMetricsF big(font);
        double widest = 1.0;
        for (const QChar ch : text) {
            if (ch.isSpace())
                continue;
            widest = std::max(widest, big.tightBoundingRect(QString(ch)).width());
        }
        font.setPixelSize(std::clamp(qRound(160.0 * inkHeight / widest), 16, 600));
        const QFontMetricsF metrics(font);
        QString chars;
        for (const QChar ch : text) {
            if (!ch.isSpace())
                chars.append(ch);
        }
        if (chars.isEmpty())
            return {};
        // Avance vertical = casi un cuerpo por carácter, como en tategaki.
        const double advance = font.pixelSize() * 1.05;
        double maxWidth = 1.0;
        double maxHeight = 1.0;
        for (const QChar ch : chars) {
            const QRectF b = metrics.tightBoundingRect(QString(ch));
            maxWidth = std::max(maxWidth, b.width());
            maxHeight = std::max(maxHeight, b.height());
        }
        const double margin = 12.0;
        const int width = std::max(8, static_cast<int>(std::ceil(maxWidth + 2.0 * margin)));
        const int height = std::max(8, static_cast<int>(std::ceil(
            (chars.size() - 1) * advance + maxHeight + 2.0 * margin)));
        QImage canvas(width, height, QImage::Format_Grayscale8);
        canvas.fill(255);
        QPainter painter(&canvas);
        painter.setFont(font);
        painter.setPen(Qt::black);
        const double centerX = width / 2.0;
        double top = margin;
        for (const QChar ch : chars) {
            const QString single(ch);
            const QRectF b = metrics.tightBoundingRect(single);
            painter.drawText(QPointF(centerX - b.center().x(), top - b.top()), single);
            top += advance;
        }
        painter.end();
        RenderedCandidate rc;
        rc.image = rotateForVertical(canvas);
        return rc;
    }

    const double unit = QFontMetricsF(font).tightBoundingRect(text).height();
    // El mapa se normaliza después a 24 px de alto: por encima de 600 px de
    // cuerpo no se gana forma y se paga en píxeles recorridos.
    font.setPixelSize(std::clamp(qRound(160.0 * inkHeight / std::max(1.0, unit)), 16, 600));

    const QFontMetricsF metrics(font);
    const QRectF bounds = metrics.boundingRect(text);
    const int width = std::max(8, static_cast<int>(std::ceil(bounds.width())) + 24);
    const int height = std::max(8, static_cast<int>(std::ceil(bounds.height())) + 24);
    QImage canvas(width, height, QImage::Format_Grayscale8);
    canvas.fill(255);

    QPainter painter(&canvas);
    painter.setFont(font);
    painter.setPen(Qt::black);
    painter.drawText(QPointF(12.0 - bounds.left(), 14.0 - bounds.top()), text);
    painter.end();

    RenderedCandidate rc;
    rc.image = canvas;
    // Cajas por carácter visible, usando el avance horizontal real de la
    // fuente: guían la segmentación del recorte objetivo por glifo.
    double x = 12.0 - bounds.left();
    for (int i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (ch.isSpace()) {
            x += metrics.horizontalAdvance(QString(ch));
            continue;
        }
        const QRectF b = metrics.tightBoundingRect(QString(ch));
        const int bx = std::max(0, static_cast<int>(std::floor(x + b.left())));
        const int by = std::max(0, static_cast<int>(std::floor(14.0 - bounds.top() + b.top())));
        const int bw = std::max(1, static_cast<int>(std::ceil(b.width())));
        const int bh = std::max(1, static_cast<int>(std::ceil(b.height())));
        rc.glyphBoxes.append(QRect(bx, by, bw, bh));
        x += metrics.horizontalAdvance(QString(ch));
    }
    return rc;
}

} // namespace

namespace {

/// Registra en el proceso las fuentes de una carpeta, sin instalar nada.
/// Es la vía de la biblioteca propia del usuario: la app no copia los
/// archivos, solo los abre mientras dura la sesión.
struct LoadedFonts {
    QVector<int> ids;
    int files = 0;
    int families = 0;
    QSet<QString> familiesSet;
    QStringList familiesNames;
};

void loadFontDirectory(const QString &root, LoadedFonts *loaded)
{
    const QStringList filters{QStringLiteral("*.ttf"), QStringLiteral("*.otf"),
                              QStringLiteral("*.ttc")};
    QDirIterator files(root, filters, QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const int id = QFontDatabase::addApplicationFont(files.next());
        if (id < 0)
            continue;
        loaded->ids.append(id);
        ++loaded->files;
        const QStringList fams = QFontDatabase::applicationFontFamilies(id);
        loaded->families += fams.size();
        for (const QString &fam : fams) {
            loaded->familiesSet.insert(fam);
            loaded->familiesNames.append(fam);
        }
    }
}

/// Firma del contenido de las carpetas del usuario: ruta, tamaño y fecha de
/// cada archivo. Si algo cambia, el índice guardado se descarta.
QByteArray folderSignature(const QStringList &dirs)
{
    QByteArrayList entries;
    for (const QString &dir : dirs) {
        QDirIterator files(dir, {QStringLiteral("*.ttf"), QStringLiteral("*.otf"),
                                 QStringLiteral("*.ttc")},
                           QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const QString path = files.next();
            const QFileInfo info(path);
            entries.append(path.toUtf8() + '|' + QByteArray::number(info.size()) + '|'
                           + QByteArray::number(info.lastModified().toSecsSinceEpoch()));
        }
    }
    // El orden del recorrido depende del sistema de archivos: se ordena antes
    // de resumir para que la firma sea estable.
    std::sort(entries.begin(), entries.end());
    QCryptographicHash hash(QCryptographicHash::Sha1);
    for (const QByteArray &entry : entries) {
        hash.addData(entry);
        hash.addData("\n");
    }
    return hash.result();
}

/// Firma de la lista de familias: si aparecen o desaparecen fuentes del
/// sistema, los valores guardados dejan de valer.
QByteArray familiesSignature(const QStringList &families)
{
    QCryptographicHash hash(QCryptographicHash::Sha1);
    for (const QString &family : families) {
        hash.addData(family.toUtf8());
        hash.addData("\n");
    }
    return hash.result();
}

QString scanKey(const QString &family, const QString &style)
{
    return family + QChar(0x1f) + style;
}

/// Clave de un texto: los valores guardados dependen solo del texto y del
/// cuerpo de medida, no del recorte.
QByteArray textSignature(const QString &text)
{
    return QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha1);
}

void writeShape(QDataStream &out, const InkShape &shape)
{
    out << bool(shape.valid) << double(shape.aspect) << double(shape.density)
        << qint32(shape.nativeHeight) << qint32(shape.coverage.width())
        << qint32(shape.coverage.height());
    if (!shape.coverage.isNull()) {
        out.writeRawData(reinterpret_cast<const char *>(shape.coverage.constBits()),
                         int(shape.coverage.sizeInBytes()));
    }
}

bool readShape(QDataStream &in, InkShape *shape)
{
    bool valid = false;
    double aspect = 0.0;
    double density = 0.0;
    qint32 nativeHeight = 0;
    qint32 width = 0;
    qint32 height = 0;
    in >> valid >> aspect >> density >> nativeHeight >> width >> height;
    if (in.status() != QDataStream::Ok || width < 0 || height < 0 || width > 4000
        || height > 4000)
        return false;
    shape->valid = valid;
    shape->aspect = aspect;
    shape->density = density;
    shape->nativeHeight = nativeHeight;
    if (width > 0 && height > 0) {
        QImage image(width, height, QImage::Format_Grayscale8);
        const int bytes = int(image.sizeInBytes());
        if (in.readRawData(reinterpret_cast<char *>(image.bits()), bytes) != bytes)
            return false;
        shape->coverage = image;
        shape->soft = image;
        soften(shape->soft);
    }
    return true;
}

/// Resultado ya calculado de un estilo para un texto y un cuerpo: la forma de
/// su línea y las notas. Es lo único que el comparador necesita para volver a
/// ordenar los mismos candidatos sin rasterizar nada.
struct HitRecord {
    bool ok = false;
    double score = 0.0;
    double lineScore = 0.0;
    double glyphScore = -1.0;
    double aspect = 0.0;
    double weight = 0.0;
    double slant = 0.0;
    double targetWeight = 0.0;
    bool statsValid = false;
    bool lettering = false;
    InkShape line;
};

QByteArray encodeHit(const HitRecord &record)
{
    QByteArray data;
    QDataStream out(&data, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_0);
    out << bool(record.ok) << double(record.score) << double(record.lineScore)
        << double(record.glyphScore) << double(record.aspect) << double(record.weight)
        << double(record.slant) << bool(record.statsValid) << bool(record.lettering)
        << double(record.targetWeight);
    writeShape(out, record.line);
    return qCompress(data, 1);
}

bool decodeHit(const QByteArray &blob, HitRecord *record)
{
    const QByteArray data = qUncompress(blob);
    if (data.isEmpty())
        return false;
    QDataStream in(data);
    in.setVersion(QDataStream::Qt_6_0);
    in >> record->ok >> record->score >> record->lineScore >> record->glyphScore
       >> record->aspect >> record->weight >> record->slant >> record->statsValid
       >> record->lettering >> record->targetWeight;
    if (in.status() != QDataStream::Ok)
        return false;
    return readShape(in, &record->line);
}

} // namespace

// ---------------------------------------------------- estilo entre alfabetos
//
// Un ideograma no se parece a una «A»: la comparación entre alfabetos no
// puede usar la forma de las letras. Se comparan medidas de estilo que se
// calculan igual en el recorte y en una muestra latina de cada fuente
// candidata: grosor del trazo respecto al alto de letra, variación del grosor
// (pincel, mano, serifa), contraste entre trazos verticales y horizontales
// (serifa frente a sans), proporción de esquinas marcadas (serifa/pincel
// frente a sans limpia y redondeada) y alineación de los trazos con los ejes
// (imprenta frente a script). Solo se ejecuta cuando la interfaz lo pide.

constexpr double kStyleRef = 64.0;           ///< Alto de letra de la máscara normalizada.
constexpr double kCrossWeightScale = 1.50;   ///< Trazo CJK por alto de glifo frente a latín.
constexpr double kCrossWeightSpread = 0.48;  ///< Tolerancia en logaritmo natural.
constexpr double kCrossVariationSpread = 0.55;
constexpr double kCrossDirectionSpread = 0.50;
constexpr double kCrossCornerBias = 0.015;   ///< Sesgo de esquinas entre ideograma y letra.
constexpr double kCrossCornerSpread = 0.60;
constexpr double kCrossAxisSpread = 0.22;
const QString kStyleProbe = QStringLiteral("Hamburgefonstiv");

/// Medidas de estilo de una muestra, independientes del alfabeto.
struct StyleSignature {
    double weight = 0.0;     ///< Grosor mediano del trazo / alto de letra.
    double variation = 0.0;  ///< Variación del grosor a lo largo del trazo.
    double direction = 0.0;  ///< log(grosor vertical / grosor horizontal).
    double corner = 0.0;     ///< Proporción de borde con esquinas marcadas.
    double axis = 0.0;       ///< Proporción de trazo alineado con los ejes.
    bool valid = false;
};

/// Las firmas de estilo solo dependen de la fuente y su estilo. Se guardan en
/// memoria: la primera búsqueda las calcula y las siguientes ya no repiten el
/// trabajo. Se vacía cuando cambian las carpetas de fuentes.
QMutex g_styleCacheMutex;
QHash<QString, StyleSignature> g_styleCache;

void clearCrossStyleCache()
{
    QMutexLocker locker(&g_styleCacheMutex);
    g_styleCache.clear();
}

bool hasVisibleFamilyName(const QString &family)
{
    for (const QChar character : family) {
        if (character.isLetterOrNumber())
            return true;
    }
    return false;
}

double stylePercentile(std::vector<double> values, double fraction)
{
    if (values.empty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const double position = fraction * (values.size() - 1);
    const size_t lower = static_cast<size_t>(position);
    const size_t upper = std::min(values.size() - 1, lower + 1);
    const double mix = position - lower;
    return values[lower] * (1.0 - mix) + values[upper] * mix;
}

/// Recorta la tinta y la escala para que la altura de letra mida kStyleRef.
/// `ink` usa 255 para tinta y 0 para fondo.
QImage normalizedStyleMask(const QImage &ink, double referenceHeight, double maxAspect = 4.5)
{
    if (ink.isNull())
        return {};
    const QImage gray = ink.convertToFormat(QImage::Format_Grayscale8);
    const int width = gray.width();
    const int height = gray.height();
    int left = width;
    int right = -1;
    int top = height;
    int bottom = -1;
    for (int y = 0; y < height; ++y) {
        const uchar *row = gray.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            if (row[x] < 128)
                continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    }
    if (right < left || bottom < top)
        return {};
    QImage crop = gray.copy(left, top, right - left + 1, bottom - top + 1);
    // Una línea muy larga no aporta más estilo y encarece mucho el análisis:
    // se toma la franja central, ancha como algo más de cuatro letras.
    const double scaleReference = referenceHeight >= 1.0 ? referenceHeight : crop.height();
    const int widest = std::max(3, qRound(scaleReference * maxAspect));
    if (crop.width() > widest) {
        const int startX = (crop.width() - widest) / 2;
        crop = crop.copy(startX, 0, widest, crop.height());
    }
    if (referenceHeight < 1.0)
        referenceHeight = crop.height();
    const double scale = kStyleRef / referenceHeight;
    const int newWidth = std::max(3, qRound(crop.width() * scale));
    const int newHeight = std::max(3, qRound(crop.height() * scale));
    QImage scaled = crop.scaled(newWidth, newHeight, Qt::IgnoreAspectRatio,
                                Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_Grayscale8);
    for (int y = 0; y < newHeight; ++y) {
        uchar *row = scaled.scanLine(y);
        for (int x = 0; x < newWidth; ++x)
            row[x] = row[x] >= 128 ? 255 : 0;
    }
    return scaled;
}

/// Alto típico de letra en una línea CJK: el de los tramos horizontales que
/// ocupan al menos el 60 % de la altura máxima. Los puntos y los acentos no
/// cuentan.
double styleLineHeight(const QImage &mask)
{
    if (mask.isNull())
        return 0.0;
    const int width = mask.width();
    const int height = mask.height();
    std::vector<uchar> columnInk(static_cast<size_t>(width), 0);
    for (int x = 0; x < width; ++x) {
        for (int y = 0; y < height; ++y) {
            if (mask.constScanLine(y)[x] >= 128) {
                columnInk[static_cast<size_t>(x)] = 1;
                break;
            }
        }
    }
    std::vector<int> heights;
    int maxHeight = 1;
    int x = 0;
    while (x < width) {
        while (x < width && !columnInk[static_cast<size_t>(x)])
            ++x;
        if (x >= width)
            break;
        const int start = x;
        while (x < width && columnInk[static_cast<size_t>(x)])
            ++x;
        int top = height;
        int bottom = -1;
        for (int column = start; column < x; ++column) {
            for (int y = 0; y < height; ++y) {
                if (mask.constScanLine(y)[column] < 128)
                    continue;
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }
        if (bottom >= top) {
            const int runHeight = bottom - top + 1;
            heights.push_back(runHeight);
            maxHeight = std::max(maxHeight, runHeight);
        }
    }
    std::vector<double> kept;
    for (int value : heights) {
        if (value * 10 >= maxHeight * 6)
            kept.push_back(value);
    }
    return kept.empty() ? 0.0 : stylePercentile(kept, 0.5);
}

/// Grosor, variación y contraste direccional de una máscara binaria.
///
/// El grosor sale del esqueleto (Zhang-Suen) y de la distancia al borde: el
/// esqueleto mide el eje del trazo y la distancia da su medio ancho. La
/// variación compara el cuarto superior e inferior de esos grosores (un pincel
/// o una serifa los reparten de forma distinta a una sans uniforme). El
/// contraste direccional compara los tramos verticales con los horizontales:
/// una serifa o una mincho tiene verticales gruesas y horizontales finas.
StyleSignature styleSignatureFromMask(const QImage &source)
{
    StyleSignature signature;
    if (source.isNull() || source.width() < 4 || source.height() < 4)
        return signature;
    const QImage mask = source.convertToFormat(QImage::Format_Grayscale8);
    const int width = mask.width();
    const int height = mask.height();
    auto ink = [&mask, width, height](int x, int y) {
        return x >= 0 && y >= 0 && x < width && y < height
            && mask.constScanLine(y)[x] >= 128;
    };
    int area = 0;
    for (int y = 0; y < height; ++y) {
        const uchar *row = mask.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            if (row[x] >= 128)
                ++area;
        }
    }
    if (area < 24)
        return signature;

    // Esquinas del contorno: proporción de píxeles de borde con poca tinta en
    // una ventana de 5x5. Las serifas y los trazos de pincel dejan esquinas
    // marcadas; una sans limpia y redondeada, no. El sesgo entre alfabetos
    // (los ideogramas tienen más esquinas que las letras latinas) se corrige
    // al puntuar.
    // Suma acumulada de tinta para contar cada ventana 5x5 en O(1).
    const int stride = width + 1;
    std::vector<int> prefix(static_cast<size_t>(stride) * (height + 1), 0);
    for (int y = 0; y < height; ++y) {
        const uchar *row = mask.constScanLine(y);
        int run = 0;
        for (int x = 0; x < width; ++x) {
            run += row[x] >= 128 ? 1 : 0;
            prefix[static_cast<size_t>(y + 1) * stride + (x + 1)] =
                prefix[static_cast<size_t>(y) * stride + (x + 1)] + run;
        }
    }
    const auto boxCount = [&prefix, stride](int x0, int y0, int x1, int y1) {
        return prefix[static_cast<size_t>(y1 + 1) * stride + (x1 + 1)]
            - prefix[static_cast<size_t>(y0) * stride + (x1 + 1)]
            - prefix[static_cast<size_t>(y1 + 1) * stride + x0]
            + prefix[static_cast<size_t>(y0) * stride + x0];
    };
    int boundary = 0;
    int sharp = 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (!ink(x, y))
                continue;
            if (ink(x - 1, y) && ink(x + 1, y) && ink(x, y - 1) && ink(x, y + 1))
                continue;
            const int around = boxCount(std::max(0, x - 2), std::max(0, y - 2),
                                        std::min(width - 1, x + 2), std::min(height - 1, y + 2));
            ++boundary;
            if (around <= 10)
                ++sharp;
        }
    }
    if (boundary > 0)
        signature.corner = static_cast<double>(sharp) / boundary;

    // Distancia al fondo (chamfer 3-4): tinta = infinito, fondo = 0.
    const int infinite = 1 << 20;
    std::vector<int> dist(static_cast<size_t>(width) * height, infinite);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            dist[static_cast<size_t>(y) * width + x] = ink(x, y) ? infinite : 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            int &value = dist[static_cast<size_t>(y) * width + x];
            if (value == 0)
                continue;
            int best = infinite;
            if (x > 0)
                best = std::min(best, dist[static_cast<size_t>(y) * width + x - 1] + 3);
            if (y > 0)
                best = std::min(best, dist[static_cast<size_t>(y - 1) * width + x] + 3);
            if (x > 0 && y > 0)
                best = std::min(best, dist[static_cast<size_t>(y - 1) * width + x - 1] + 4);
            if (x + 1 < width && y > 0)
                best = std::min(best, dist[static_cast<size_t>(y - 1) * width + x + 1] + 4);
            value = std::min(value, best);
        }
    }
    for (int y = height - 1; y >= 0; --y) {
        for (int x = width - 1; x >= 0; --x) {
            int &value = dist[static_cast<size_t>(y) * width + x];
            if (value == 0)
                continue;
            int best = infinite;
            if (x + 1 < width)
                best = std::min(best, dist[static_cast<size_t>(y) * width + x + 1] + 3);
            if (y + 1 < height)
                best = std::min(best, dist[static_cast<size_t>(y + 1) * width + x] + 3);
            if (x + 1 < width && y + 1 < height)
                best = std::min(best, dist[static_cast<size_t>(y + 1) * width + x + 1] + 4);
            if (x > 0 && y + 1 < height)
                best = std::min(best, dist[static_cast<size_t>(y + 1) * width + x - 1] + 4);
            value = std::min(value, best);
        }
    }

    // Esqueleto de un píxel (Zhang-Suen).
    std::vector<uchar> skeleton(static_cast<size_t>(width) * height, 0);
    for (int y = 0; y < height; ++y) {
        const uchar *row = mask.constScanLine(y);
        for (int x = 0; x < width; ++x)
            skeleton[static_cast<size_t>(y) * width + x] = row[x] >= 128 ? 1 : 0;
    }
    auto get = [&skeleton, width, height](int x, int y) -> int {
        return (x >= 0 && y >= 0 && x < width && y < height)
            ? skeleton[static_cast<size_t>(y) * width + x] : 0;
    };
    for (int iteration = 0; iteration < 80; ++iteration) {
        bool changed = false;
        for (int step = 0; step < 2; ++step) {
            std::vector<size_t> remove;
            for (int y = 1; y + 1 < height; ++y) {
                for (int x = 1; x + 1 < width; ++x) {
                    if (!get(x, y))
                        continue;
                    const int p2 = get(x, y - 1);
                    const int p3 = get(x + 1, y - 1);
                    const int p4 = get(x + 1, y);
                    const int p5 = get(x + 1, y + 1);
                    const int p6 = get(x, y + 1);
                    const int p7 = get(x - 1, y + 1);
                    const int p8 = get(x - 1, y);
                    const int p9 = get(x - 1, y - 1);
                    const int neighbours = p2 + p3 + p4 + p5 + p6 + p7 + p8 + p9;
                    if (neighbours < 2 || neighbours > 6)
                        continue;
                    const int sequence[9] = {p2, p3, p4, p5, p6, p7, p8, p9, p2};
                    int transitions = 0;
                    for (int k = 0; k < 8; ++k) {
                        if (!sequence[k] && sequence[k + 1])
                            ++transitions;
                    }
                    if (transitions != 1)
                        continue;
                    if (step == 0) {
                        if (p2 * p4 * p6 != 0 || p4 * p6 * p8 != 0)
                            continue;
                    } else {
                        if (p2 * p4 * p8 != 0 || p2 * p6 * p8 != 0)
                            continue;
                    }
                    remove.push_back(static_cast<size_t>(y) * width + x);
                }
            }
            for (size_t index : remove)
                skeleton[index] = 0;
            if (!remove.empty())
                changed = true;
        }
        if (!changed)
            break;
    }

    std::vector<double> thickness;
    std::vector<double> horizontal;
    std::vector<double> vertical;
    int oriented = 0;
    int aligned = 0;
    for (int y = 1; y + 1 < height; ++y) {
        for (int x = 1; x + 1 < width; ++x) {
            if (!get(x, y))
                continue;
            thickness.push_back(2.0 * dist[static_cast<size_t>(y) * width + x] / 3.0);
            // Dirección local del esqueleto en un contorno de radio 2.
            double sumXX = 0.0;
            double sumYY = 0.0;
            double sumXY = 0.0;
            int count = 0;
            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    if (!get(x + dx, y + dy))
                        continue;
                    sumXX += dx * dx;
                    sumYY += dy * dy;
                    sumXY += dx * dy;
                    ++count;
                }
            }
            if (count < 4)
                continue;
            const double trace = sumXX + sumYY;
            const double determinant = sumXX * sumYY - sumXY * sumXY;
            const double disc = std::sqrt(std::max(0.0, trace * trace / 4.0 - determinant));
            const double major = trace / 2.0 + disc;
            const double minor = trace / 2.0 - disc;
            if (major <= 0.0 || minor / major >= 0.15)
                continue; // esquina o cruce: no marca una dirección
            double vx = 0.0;
            double vy = 0.0;
            if (std::abs(sumXY) > 1e-6) {
                vx = major - sumYY;
                vy = sumXY;
            } else {
                vx = sumXX >= sumYY ? 1.0 : 0.0;
                vy = sumXX >= sumYY ? 0.0 : 1.0;
            }
            const double angle = std::atan2(std::abs(vy), std::abs(vx));
            ++oriented;
            if (angle < M_PI / 12.0 || angle > 5.0 * M_PI / 12.0)
                ++aligned;
            const double thicknessHere = 2.0 * dist[static_cast<size_t>(y) * width + x] / 3.0;
            if (angle < M_PI / 8.0)
                horizontal.push_back(thicknessHere);
            else if (angle > 3.0 * M_PI / 8.0)
                vertical.push_back(thicknessHere);
        }
    }
    if (oriented > 20)
        signature.axis = static_cast<double>(aligned) / oriented;
    if (thickness.empty())
        return signature;
    const double medianThickness = stylePercentile(thickness, 0.5);
    if (medianThickness <= 0.0)
        return signature;
    signature.weight = medianThickness / kStyleRef;
    signature.variation = (stylePercentile(thickness, 0.75)
                           - stylePercentile(thickness, 0.25))
        / std::max(0.3, medianThickness);
    if (horizontal.size() >= 20 && vertical.size() >= 20) {
        const double horizontalMedian = stylePercentile(horizontal, 0.5);
        const double verticalMedian = stylePercentile(vertical, 0.5);
        signature.direction = std::log((verticalMedian + 0.3) / (horizontalMedian + 0.3));
    }
    signature.valid = true;
    return signature;
}

/// Firma de estilo de una fuente: se dibuja siempre el mismo texto latino con
/// mayúscula, ascendentes, descendentes y letras redondas y rectas, y se
/// normaliza por la altura de la mayúscula.
StyleSignature computeStyleSignatureForFont(const QString &family, const QString &style)
{
    QFont font = QFontDatabase::font(family, style, 12);
    font.setStyleStrategy(QFont::PreferAntialias);
    font.setHintingPreference(QFont::PreferNoHinting);
    font.setPixelSize(120);
    const QFontMetricsF metrics(font);
    const QRectF bounds = metrics.boundingRect(kStyleProbe);
    const double capHeight = metrics.tightBoundingRect(QStringLiteral("H")).height();
    if (bounds.width() < 1.0 || bounds.height() < 1.0 || capHeight < 1.0)
        return {};
    const int width = std::max(8, static_cast<int>(std::ceil(bounds.width())) + 40);
    const int height = std::max(8, static_cast<int>(std::ceil(bounds.height())) + 40);
    QImage canvas(width, height, QImage::Format_Grayscale8);
    canvas.fill(255);
    QPainter painter(&canvas);
    painter.setFont(font);
    painter.setPen(Qt::black);
    painter.drawText(QPointF(20.0 - bounds.left(), 20.0 - bounds.top()), kStyleProbe);
    painter.end();
    for (int y = 0; y < height; ++y) {
        uchar *row = canvas.scanLine(y);
        for (int x = 0; x < width; ++x)
            row[x] = 255 - row[x];
    }
    // La muestra latina cabe entera (su ancho ronda siete alturas de mayúscula).
    return styleSignatureFromMask(normalizedStyleMask(canvas, capHeight, 9.0));
}

StyleSignature styleSignatureForFont(const QString &family, const QString &style)
{
    const QString key = family + QLatin1Char('\n') + style;
    {
        QMutexLocker locker(&g_styleCacheMutex);
        const auto it = g_styleCache.constFind(key);
        if (it != g_styleCache.constEnd())
            return it.value();
    }
    const StyleSignature signature = computeStyleSignatureForFont(family, style);
    if (signature.valid) {
        QMutexLocker locker(&g_styleCacheMutex);
        g_styleCache.insert(key, signature);
    }
    return signature;
}

/// Parecido de estilo entre dos firmas: 1 es igual y baja al separarse el
/// grosor, la variación o el contraste direccional. No es una probabilidad.
double crossStyleScore(const StyleSignature &target, const StyleSignature &candidate)
{
    if (!target.valid || !candidate.valid)
        return 0.0;
    const double targetWeight = std::max(0.015, target.weight * kCrossWeightScale);
    const double candidateWeight = std::max(0.015, candidate.weight);
    const double dw = std::log(targetWeight / candidateWeight) / kCrossWeightSpread;
    const double dv = (target.variation - candidate.variation) / kCrossVariationSpread;
    const double dd = (target.direction - candidate.direction) / kCrossDirectionSpread;
    const double dc = std::log((candidate.corner + kCrossCornerBias + 0.015)
                              / (target.corner + 0.015))
        / kCrossCornerSpread;
    const double da = (target.axis - candidate.axis) / kCrossAxisSpread;
    const double distance = dw * dw + dv * dv + 0.8 * dd * dd
        + dc * dc + 0.5 * da * da;
    return std::exp(-0.5 * distance);
}

QString styleLanguageCode(const QString &language)
{
    QString code = language.trimmed().toLower();
    const int dash = code.indexOf(QLatin1Char('-'));
    if (dash >= 0)
        code = code.left(dash);
    const int underscore = code.indexOf(QLatin1Char('_'));
    if (underscore >= 0)
        code = code.left(underscore);
    return code;
}

/// Idiomas de destino con alfabeto latino que la búsqueda entre alfabetos
/// entiende. El resto (ruso, japonés, chino, coreano...) no tiene un
/// equivalente latino directo y se rechaza con un aviso claro.
bool isLatinLanguageCode(const QString &language)
{
    static const QSet<QString> codes = {
        QStringLiteral("es"), QStringLiteral("en"), QStringLiteral("fr"),
        QStringLiteral("de"), QStringLiteral("it"), QStringLiteral("pt"),
        QStringLiteral("nl"), QStringLiteral("ca"), QStringLiteral("gl"),
        QStringLiteral("eu"), QStringLiteral("tr"), QStringLiteral("pl"),
        QStringLiteral("cs"), QStringLiteral("sk"), QStringLiteral("ro"),
        QStringLiteral("hu"), QStringLiteral("sv"), QStringLiteral("da"),
        QStringLiteral("no"), QStringLiteral("nb"), QStringLiteral("nn"),
        QStringLiteral("fi"), QStringLiteral("vi"), QStringLiteral("id"),
        QStringLiteral("ms"), QStringLiteral("hr"), QStringLiteral("sl"),
        QStringLiteral("lt"), QStringLiteral("lv"), QStringLiteral("et"),
        QStringLiteral("is"), QStringLiteral("ga"), QStringLiteral("cy"),
        QStringLiteral("sq"), QStringLiteral("af"), QStringLiteral("sw"),
        QStringLiteral("tl"), QStringLiteral("fil"), QStringLiteral("mt"),
        QStringLiteral("lb"), QStringLiteral("eo"), QStringLiteral("co"),
        QStringLiteral("fy"), QStringLiteral("gd"), QStringLiteral("br"),
        QStringLiteral("oc"), QStringLiteral("ha"), QStringLiteral("yo"),
        QStringLiteral("ig"), QStringLiteral("zu"), QStringLiteral("xh"),
    };
    return codes.contains(styleLanguageCode(language));
}

/// Muestra corta en el idioma de destino para cuando el bloque todavía no
/// tiene traducción. Incluye las letras propias del idioma (ñ, ç, ü, ß...).
QString latinSampleForLanguage(const QString &language)
{
    const QString code = styleLanguageCode(language);
    if (code == QLatin1String("es"))
        return QStringLiteral("¡Hola! ¿Qué tal? Mañana te veo.");
    if (code == QLatin1String("en"))
        return QStringLiteral("Hello, how are you today?");
    if (code == QLatin1String("fr"))
        return QStringLiteral("Bonjour, comment ça va ? Très bien, merci.");
    if (code == QLatin1String("de"))
        return QStringLiteral("Hallo, wie geht es dir? Schöne Grüße.");
    if (code == QLatin1String("it"))
        return QStringLiteral("Ciao, come stai? Perché no?");
    if (code == QLatin1String("pt"))
        return QStringLiteral("Olá, tudo bem? Não se preocupe, coração.");
    if (code == QLatin1String("nl"))
        return QStringLiteral("Hallo, hoe gaat het met je?");
    if (code == QLatin1String("ca"))
        return QStringLiteral("Hola, com estàs? Demà passat.");
    if (code == QLatin1String("gl"))
        return QStringLiteral("Ola, que tal? Mañá imos alá.");
    if (code == QLatin1String("eu"))
        return QStringLiteral("Kaixo, zer moduz? Bihar ikusiko gara.");
    if (code == QLatin1String("tr"))
        return QStringLiteral("Merhaba, nasılsın? Şöyle güzel.");
    if (code == QLatin1String("pl"))
        return QStringLiteral("Cześć, jak się masz? Dziękuję.");
    if (code == QLatin1String("cs") || code == QLatin1String("sk"))
        return QStringLiteral("Ahoj, jak se máš? Děkuji.");
    if (code == QLatin1String("ro"))
        return QStringLiteral("Bună, ce faci? Mulțumesc.");
    if (code == QLatin1String("hu"))
        return QStringLiteral("Szia, hogy vagy? Köszönöm.");
    if (code == QLatin1String("sv"))
        return QStringLiteral("Hej, hur mår du? Tack så mycket.");
    if (code == QLatin1String("da") || code == QLatin1String("no")
        || code == QLatin1String("nb") || code == QLatin1String("nn"))
        return QStringLiteral("Hej, hvordan går det? Tak.");
    if (code == QLatin1String("fi"))
        return QStringLiteral("Hei, mitä kuuluu? Kiitos.");
    if (code == QLatin1String("vi"))
        return QStringLiteral("Xin chào, bạn có khỏe không?");
    if (code == QLatin1String("id") || code == QLatin1String("ms"))
        return QStringLiteral("Halo, apa kabar? Terima kasih.");
    return QStringLiteral("Hola, ¿qué tal? Mañana, ça va très bien.");
}

/// Letras y cifras del alfabeto latino (incluye ñ, ç, ü, ß, œ, ł, ș...).
bool isLatinLetterOrDigit(uint codePoint)
{
    if (codePoint >= '0' && codePoint <= '9')
        return true;
    if ((codePoint >= 'A' && codePoint <= 'Z') || (codePoint >= 'a' && codePoint <= 'z'))
        return true;
    if (codePoint >= 0x00C0 && codePoint <= 0x00FF)
        return codePoint != 0x00D7 && codePoint != 0x00F7;
    if (codePoint >= 0x0100 && codePoint <= 0x024F)
        return true;
    return codePoint >= 0x1E00 && codePoint <= 0x1EFF;
}

/// Estilos que aportan peso distinto: regular, negrita, media, fina y extra
/// gruesa, sin cursivas. Una familia con veinte variantes no llena la lista
/// con estilos casi iguales.
QStringList crossStyleChoices(const QStringList &styles)
{
    auto weightRank = [](const QString &style) {
        const QString lower = style.toLower();
        if (lower.contains(QStringLiteral("thin")) || lower.contains(QStringLiteral("hairline")))
            return 1;
        if (lower.contains(QStringLiteral("extralight"))
            || lower.contains(QStringLiteral("extra light"))
            || lower.contains(QStringLiteral("ultralight"))
            || lower.contains(QStringLiteral("ultra light")))
            return 2;
        if (lower.contains(QStringLiteral("semibold")) || lower.contains(QStringLiteral("semi bold"))
            || lower.contains(QStringLiteral("demibold"))
            || lower.contains(QStringLiteral("demi bold")))
            return 6;
        if (lower.contains(QStringLiteral("extrabold")) || lower.contains(QStringLiteral("extra bold"))
            || lower.contains(QStringLiteral("ultrabold"))
            || lower.contains(QStringLiteral("ultra bold")))
            return 8;
        if (lower.contains(QStringLiteral("black")) || lower.contains(QStringLiteral("heavy")))
            return 9;
        if (lower.contains(QStringLiteral("bold")))
            return 7;
        if (lower.contains(QStringLiteral("medium")))
            return 5;
        if (lower.contains(QStringLiteral("light")))
            return 3;
        return 4;
    };
    QStringList upright;
    for (const QString &style : styles) {
        const QString lower = style.toLower();
        if (lower.contains(QStringLiteral("italic")) || lower.contains(QStringLiteral("oblique"))
            || lower.contains(QStringLiteral("inclined")))
            continue;
        upright.append(style);
    }
    if (upright.isEmpty())
        upright = styles;
    const auto matchesBucket = [&weightRank](int rank, int bucket) {
        if (bucket == 4)
            return rank == 4;
        if (bucket == 7)
            return rank == 7;
        if (bucket == 5)
            return rank == 5 || rank == 6;
        if (bucket == 3)
            return rank >= 1 && rank <= 3;
        return rank >= 8;
    };
    QStringList chosen;
    const int buckets[] = {4, 7, 5, 3, 8};
    for (int bucket : buckets) {
        for (const QString &style : upright) {
            if (!matchesBucket(weightRank(style), bucket))
                continue;
            if (!chosen.contains(style))
                chosen.append(style);
            break;
        }
    }
    if (chosen.isEmpty() && !upright.isEmpty())
        chosen.append(upright.first());
    return chosen;
}

/// Origen y licencia de una candidata. La usan la búsqueda normal y la de
/// estilo entre alfabetos para que una misma fuente se presente igual.
void FontMatcherPlugin::assignProvenance(FontCandidate *candidate, const QString &family) const
{
    if (m_catalogFamilies.contains(family) && family.startsWith(QStringLiteral("Komika"))) {
        const bool hands = family.contains(QStringLiteral("Hand"))
            || family.contains(QStringLiteral("Jam"));
        candidate->sourceUrl = hands ? QStringLiteral("https://www.dafont.com/komika-hands.font")
                                    : QStringLiteral("https://www.dafont.com/komika-text.font");
        candidate->licenseNote = tr("Catálogo DaFont: Komika, Vigilante Typeface Corporation / Apostrophic Labs. Avisos originales en licenses/fonts/komika_*-LICENSE.txt.");
    } else if (m_catalogFamilies.contains(family)) {
        candidate->sourceUrl = QStringLiteral("https://fonts.google.com/specimen/%1")
            .arg(QString::fromLatin1(QUrl::toPercentEncoding(family)));
        candidate->licenseNote = tr("Catálogo incluido: SIL Open Font License 1.1. Licencia en licenses/fonts.");
    } else if (isOnlineFamily(family, m_extraDirs, m_extraFamilyNames)) {
        // Respaldo en línea (online-fonts): cada fuente conserva su origen.
        // DaFont no tiene licencia uniforme: nunca se presenta como apta
        // para uso comercial; hay que revisar la ficha de cada fuente.
        // La familia interna a veces difiere en espacios (`DigitalStrip`
        // frente a `Digital Strip`): se compara sin espacios ni mayúsculas.
        const auto norm = [](const QString &name) {
            return name.toLower().remove(QStringLiteral(" "));
        };
        const QString key = norm(family);
        bool isGoogle = false;
        for (const QString &googleName : googleFamilySlugs) {
            if (norm(googleName) == key) {
                isGoogle = true;
                candidate->sourceUrl = QStringLiteral("https://fonts.google.com/specimen/%1")
                    .arg(QString::fromLatin1(QUrl::toPercentEncoding(googleName)));
                break;
            }
        }
        const bool isLeague = key.startsWith(QStringLiteral("blackout"));
        const bool isIndestructible = key == QStringLiteral("jost") || key == QStringLiteral("jost*" )
                                      || key.startsWith(QStringLiteral("jost "));
        if (isLeague || isIndestructible) {
            candidate->sourceUrl = isLeague
                ? QStringLiteral("https://www.theleagueofmoveabletype.com/blackout")
                : QStringLiteral("https://indestructibletype.com/Jost.html");
            candidate->licenseNote = (isLeague ? QStringLiteral("The League of Moveable Type: ")
                                             : QStringLiteral("indestructible type: "))
                + tr("SIL Open Font License 1.1. Uso comercial permitido. Licencia en la carpeta de descargas.");
        } else if (isGoogle) {
            candidate->licenseNote = tr("Google Fonts: SIL Open Font License 1.1, uso comercial permitido.");
        } else {
            const auto lookup = [&key, &norm](const QHash<QString, QString> &map) {
                for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
                    if (norm(it.key()) == key)
                        return it.value();
                }
                return QString();
            };
            const QString daSlug = lookup(daFontSlugs);
            const QString daFullSlug = lookup(daFontFullSlugs);
            const QString fsSlug = lookup(fontSourceSlugs);
            const QString fshSlug = lookup(fontShareSlugs);
            const QString oflSlug = lookup(openFontLibrarySlugs);
            const QString fpSlug = lookup(fontPicnicSlugs);
            const QString vvSlug = lookup(velvetyneSlugs);
            const QString clSlug = lookup(collletttivoSlugs);
            const QString memeSlug = lookup(fontMemeSlugs);
            const QString fdlSlug = lookup(fontDownloadSlugs);
            const QString fgSlug = lookup(fontGetSlugs);
            QString sqSlug;
            for (const QString &sqName : squirrelFamilies) {
                if (norm(sqName) == key) {
                    sqSlug = sqName.toLower().replace(QStringLiteral(" "), QStringLiteral("-"));
                    break;
                }
            }
            if (!daSlug.isEmpty() || !daFullSlug.isEmpty()) {
                const QString slug = daSlug.isEmpty() ? daFullSlug : daSlug;
                candidate->sourceUrl = QStringLiteral("https://www.dafont.com/%1.font").arg(slug);
                candidate->licenseNote = tr("DaFont: licencia por fuente, muchas solo para uso personal. NO es apta para uso comercial sin permiso del autor: revisa la ficha.");
            } else if (!memeSlug.isEmpty()) {
                candidate->sourceUrl = QStringLiteral("https://fontmeme.com/fonts/%1-font/").arg(memeSlug);
                candidate->licenseNote = tr("FontMeme: licencia por fuente. Revisa la ficha antes de uso comercial.");
            } else if (!fdlSlug.isEmpty()) {
                candidate->sourceUrl = QStringLiteral("https://font.download/font/%1").arg(fdlSlug);
                candidate->licenseNote = tr("Font.Download: licencia por fuente. Revisa la ficha antes de uso comercial.");
            } else if (!fgSlug.isEmpty()) {
                candidate->sourceUrl = QStringLiteral("https://www.fontget.com/font/%1/").arg(fgSlug);
                candidate->licenseNote = tr("FontGet: licencia por fuente. Revisa la ficha antes de uso comercial.");
            } else if (!sqSlug.isEmpty()) {
                candidate->sourceUrl = QStringLiteral("https://www.fontsquirrel.com/fonts/%1").arg(sqSlug);
                candidate->licenseNote = tr("Font Squirrel: verificado para uso comercial. Revisa la licencia de la ficha.");
            } else if (!fsSlug.isEmpty()) {
                candidate->sourceUrl = QStringLiteral("https://fontsource.org/fonts/%1").arg(fsSlug);
                candidate->licenseNote = tr("Fontsource: archivo abierto de fuentes libres (OFL/Apache), TTF servido por jsDelivr. Uso comercial permitido.");
            } else if (!fshSlug.isEmpty()) {
                candidate->sourceUrl = QStringLiteral("https://www.fontshare.com/fonts/%1").arg(fshSlug);
                candidate->licenseNote = tr("Fontshare (Indian Type Foundry): gratis para uso personal y comercial, pero no es OFL. Revisa la licencia del ZIP.");
            } else if (!oflSlug.isEmpty()) {
                candidate->sourceUrl = QStringLiteral("https://fontlibrary.org/en/font/%1").arg(oflSlug);
                candidate->licenseNote = tr("Open Font Library: licencia libre (OFL u otra abierta). Revisa la licencia del ZIP.");
            } else if (!fpSlug.isEmpty()) {
                candidate->sourceUrl = QStringLiteral("https://fontpicnic.com/fonts/%1").arg(fpSlug);
                candidate->licenseNote = tr("FontPicnic: archivo abierto, SIL Open Font License 1.1. Uso comercial permitido.");
            } else if (!vvSlug.isEmpty()) {
                candidate->sourceUrl = QStringLiteral("https://velvetyne.fr/fonts/%1/").arg(vvSlug);
                candidate->licenseNote = tr("Velvetyne: SIL Open Font License 1.1. Uso comercial permitido.");
            } else if (!clSlug.isEmpty()) {
                candidate->sourceUrl = QStringLiteral("https://www.collletttivo.it/typefaces/%1").arg(clSlug);
                candidate->licenseNote = tr("Collletttivo: SIL Open Font License 1.1. Uso comercial permitido.");
            } else {
                candidate->sourceUrl = QString();
                candidate->licenseNote = tr("Fuente en línea: revisa la licencia de la ficha antes de uso comercial.");
            }
        }
    } else {
        candidate->sourceUrl = QString();
        candidate->licenseNote = tr("Fuente del sistema: comprueba su licencia antes de usarla.");
    }
}

FontMatchResponse FontMatcherPlugin::matchAcrossScripts(const FontMatchRequest &request)
{
    QElapsedTimer timer;
    timer.start();
    FontMatchResponse response;
    const QString language = styleLanguageCode(request.targetLanguage);
    if (!isLatinLanguageCode(language)) {
        response.error = tr("Elige un idioma de destino en alfabeto latino (español, inglés, francés…) para buscar un equivalente de estilo.");
        return response;
    }

    // El texto de destino es la traducción del bloque; si aún no la hay, una
    // muestra corta del idioma. Solo sus letras y cifras latinas obligan a la
    // fuente a tener glifos: la puntuación no descarta una candidata.
    QString preview = normalizeMatchText(request.targetText).trimmed();
    QVector<uint> coveragePoints;
    QString coverageChars;
    const auto collectCoverage = [&coveragePoints, &coverageChars](const QString &sample) {
        coveragePoints.clear();
        coverageChars.clear();
        for (const QChar character : sample) {
            const uint codePoint = character.unicode();
            if (!isLatinLetterOrDigit(codePoint) || coveragePoints.contains(codePoint))
                continue;
            coveragePoints.append(codePoint);
            coverageChars.append(character);
        }
    };
    collectCoverage(preview);
    if (coveragePoints.isEmpty()) {
        preview = latinSampleForLanguage(language);
        collectCoverage(preview);
    }

    QVector<uint> probePoints;
    QString probeChars;
    for (const QChar character : kStyleProbe) {
        const uint codePoint = character.unicode();
        if (probePoints.contains(codePoint))
            continue;
        probePoints.append(codePoint);
        probeChars.append(character);
    }

    if (request.crop.isNull() || request.crop.width() < 6 || request.crop.height() < 6) {
        response.error = tr("El recorte no tiene trazos suficientes para comparar estilo.");
        return response;
    }
    const QImage targetCrop = request.vertical ? rotateForVertical(request.crop) : request.crop;

    // Máscaras de tinta del recorte: la normal, la de relleno claro con
    // contorno y la de relleno de color. Cada variante se mide entera; la
    // candidata se queda con la que más se parezca, así un rótulo con borde
    // añadido o con relleno blanco no falsea su grosor.
    QVector<QImage> targetMasks;
    const QImage coverage = coverageFromImage(targetCrop, 0);
    if (!coverage.isNull())
        targetMasks.append(coverage);
    QImage lightInk = et::detail::lightFillBinary(targetCrop, true);
    if (!lightInk.isNull()) {
        qint64 ink = 0;
        for (int y = 0; y < lightInk.height(); ++y) {
            const uchar *row = lightInk.constScanLine(y);
            for (int x = 0; x < lightInk.width(); ++x)
                ink += row[x] == 0 ? 1 : 0;
        }
        const qint64 total = static_cast<qint64>(lightInk.width()) * lightInk.height();
        if (ink * 100 >= total * 12) {
            lightInk.invertPixels();
            targetMasks.append(lightInk);
        }
    }
    const QImage colored = coloredFillCoverage(targetCrop);
    if (!colored.isNull())
        targetMasks.append(colored);
    const QImage lightFilled = lightFillCoverage(targetCrop);
    if (!lightFilled.isNull())
        targetMasks.append(lightFilled);

    QVector<StyleSignature> targetSignatures;
    for (const QImage &mask : targetMasks) {
        const QImage line = trimToDominantLine(mask);
        double height = styleLineHeight(line);
        if (height < 4.0)
            height = line.height();
        const QImage normalized = normalizedStyleMask(line, height);
        const StyleSignature signature = styleSignatureFromMask(normalized);
        if (signature.valid)
            targetSignatures.append(signature);
    }
    if (targetSignatures.isEmpty()) {
        response.error = tr("El recorte no tiene trazos suficientes para comparar estilo.");
        return response;
    }
    if (qEnvironmentVariableIsSet("ET_FONT_CROSS_DEBUG")) {
        fprintf(stdout, "CROSS idioma=%s texto=%s variantes=%d\n", qPrintable(language),
                qPrintable(preview.left(40)), static_cast<int>(targetSignatures.size()));
        for (const StyleSignature &target : targetSignatures)
            fprintf(stdout, "CROSS objetivo peso=%.3f var=%.3f dir=%.3f esq=%.3f eje=%.3f\n",
                    target.weight, target.variation, target.direction, target.corner,
                    target.axis);
    }

    auto report = [&request](int step, int total) {
        return !request.control
            || request.control->reportProgress(tr("Comparando estilo entre alfabetos"), step, total);
    };
    if (request.control && request.control->isCancelled()) {
        response.cancelled = true;
        return response;
    }

    QFontDatabase database;
    const QStringList families = database.families();
    struct StyleEntry {
        QString family;
        QString style;
        StyleSignature signature;
    };
    std::vector<std::vector<StyleEntry>> perFamily(families.size());
    std::atomic<bool> workerCancelled{false};
    std::atomic<int> progress{0};
    parallelFor(families.size(), [&](size_t begin, size_t end) {
        for (size_t raw = begin; raw < end; ++raw) {
            if (workerCancelled.load(std::memory_order_relaxed))
                return;
            if ((++progress & 31) == 0
                && !report(progress.load(), static_cast<int>(families.size()))) {
                workerCancelled.store(true, std::memory_order_relaxed);
                return;
            }
            const QString &family = families.at(static_cast<int>(raw));
            if (!hasVisibleFamilyName(family) || isIconFamily(family) || isGenericFamily(family))
                continue;
            const bool isCatalog = m_catalogFamilies.contains(family);
            const bool isOnline = m_extraFamilyNames.contains(family);
            if (m_onlineOnly && !isOnline)
                continue;
            if (isCatalog && !m_catalogEnabled)
                continue;
            const QStringList styles = crossStyleChoices(database.styles(family));
            std::vector<StyleEntry> &out = perFamily[raw];
            for (const QString &style : styles) {
                if (!database.isSmoothlyScalable(family, style))
                    continue;
                QFont font = database.font(family, style, 12);
                font.setStyleStrategy(QFont::PreferAntialias);
                font.setHintingPreference(QFont::PreferNoHinting);
                font.setPixelSize(64);
                const QRawFont rawFont = QRawFont::fromFont(font);
                bool covered = false;
                bool cjkPrimary = false;
                if (rawFont.isValid()) {
                    covered = true;
                    for (uint codePoint : probePoints) {
                        if (!rawFont.supportsCharacter(codePoint)) {
                            covered = false;
                            break;
                        }
                    }
                    if (covered) {
                        for (uint codePoint : coveragePoints) {
                            if (!rawFont.supportsCharacter(codePoint)) {
                                covered = false;
                                break;
                            }
                        }
                    }
                    cjkPrimary = rawFont.supportsCharacter(0x3042)
                        || rawFont.supportsCharacter(0xAC00)
                        || rawFont.supportsCharacter(0x4E00);
                } else {
                    covered = fontHasGlyphs(font, probePoints, probeChars)
                        && fontHasGlyphs(font, coveragePoints, coverageChars);
                }
                if (!covered || cjkPrimary)
                    continue; // falta un glifo, o es una fuente CJK y no el equivalente latino
                if (QFontInfo(font).fixedPitch())
                    continue; // monoespaciada: no es la voz proporcional de un rótulo
                const StyleSignature signature = styleSignatureForFont(family, style);
                if (!signature.valid)
                    continue;
                out.push_back({family, style, signature});
            }
        }
    });
    if (workerCancelled.load()) {
        response.cancelled = true;
        return response;
    }

    struct Scored {
        QString family;
        QString style;
        StyleSignature signature;
        double score = 0.0;
    };
    std::vector<Scored> scored;
    for (const std::vector<StyleEntry> &list : perFamily) {
        for (const StyleEntry &entry : list) {
            double best = 0.0;
            for (const StyleSignature &targetSignature : targetSignatures)
                best = std::max(best, crossStyleScore(targetSignature, entry.signature));
            if (best <= 0.02)
                continue;
            scored.push_back({entry.family, entry.style, entry.signature, best});
        }
    }
    std::sort(scored.begin(), scored.end(), [](const Scored &a, const Scored &b) {
        if (std::abs(a.score - b.score) > 1e-9)
            return a.score > b.score;
        if (a.family != b.family)
            return a.family < b.family;
        return a.style < b.style;
    });
    // Mejor estilo por familia: se ofrecen familias distintas, no cinco pesos
    // de la misma fuente. El estilo elegido es el que mejor encaja en peso y
    // clase con el recorte.
    std::vector<Scored> unique;
    QSet<QString> seenFamilies;
    for (const Scored &entry : scored) {
        if (seenFamilies.contains(entry.family))
            continue;
        seenFamilies.insert(entry.family);
        unique.push_back(entry);
    }
    if (qEnvironmentVariableIsSet("ET_FONT_CROSS_DEBUG")) {
        const size_t dump = std::min<size_t>(unique.size(), 20);
        for (size_t i = 0; i < dump; ++i) {
            fprintf(stdout, "CROSS %02zu %-26s %-14s %.3f peso=%.3f var=%.3f dir=%.3f esq=%.3f eje=%.3f\n",
                    i + 1, qPrintable(unique[i].family), qPrintable(unique[i].style),
                    unique[i].score, unique[i].signature.weight,
                    unique[i].signature.variation, unique[i].signature.direction,
                    unique[i].signature.corner, unique[i].signature.axis);
        }
        fflush(stdout);
    }
    if (qEnvironmentVariableIsSet("ET_FONT_STATS")) {
        fprintf(stdout, "CROSS tiempo: %lld ms, %d familias, %d estilos con firma\n",
                static_cast<long long>(timer.elapsed()), static_cast<int>(families.size()),
                static_cast<int>(scored.size()));
    }

    int returned = 0;
    for (const Scored &entry : unique) {
        if (returned >= kMaxCandidates)
            break;
        FontCandidate candidate;
        candidate.family = tr("%1 — %2").arg(entry.family, entry.style);
        candidate.score = entry.score;
        candidate.reliable = entry.score >= kReliableScore;
        assignProvenance(&candidate, entry.family);
        response.candidates.append(candidate);
        ++returned;
    }
    response.ok = true;
    return response;
}

FontMatcherPlugin::FontMatcherPlugin()
{
    // El constructor se ejecuta al cargar el plugin en el hilo de la interfaz.
    // Registro privado al proceso: no instala ni cambia fuentes de Windows.
    QDirIterator files(QStringLiteral(":/font-catalog"), {QStringLiteral("*.ttf")},
                       QDir::Files);
    while (files.hasNext()) {
        const int id = QFontDatabase::addApplicationFont(files.next());
        for (const QString &family : QFontDatabase::applicationFontFamilies(id))
            m_catalogFamilies.insert(family);
    }


    // ET_FONT_DIR (carpetas separadas por ';') hace lo mismo que configurar la
    // carpeta en Ajustes, pero solo para esta ejecución: sirve para medir sin
    // tocar los ajustes guardados del usuario.
    const QString envDirs = QString::fromLocal8Bit(qgetenv("ET_FONT_DIR"));
    if (!envDirs.isEmpty()) {
        QString error;
        if (!setExtraFontDirectories(envDirs.split(QLatin1Char(';'), Qt::SkipEmptyParts), &error)
            && qEnvironmentVariableIsSet("ET_FONT_STATS"))
            fprintf(stdout, "BIBLIOTECA: %s\n", qPrintable(error));
    }
}

QString FontMatcherPlugin::scanCachePath() const
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (dir.isEmpty())
        dir = QDir::tempPath() + QStringLiteral("/editortrad");
    QDir().mkpath(dir);
    return dir + QStringLiteral("/font-scan-v1.dat");
}

void FontMatcherPlugin::loadScanCache()
{
    if (m_scanLoadTried)
        return;
    m_scanLoadTried = true;
    QFile file(scanCachePath());
    if (!file.open(QIODevice::ReadOnly))
        return;
    QDataStream in(&file);
    in.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0;
    quint32 version = 0;
    in >> magic >> version;
    if (magic != 0x45544653u || version != 3)
        return;
    QByteArray folder;
    QByteArray families;
    in >> folder >> families;
    quint32 texts = 0;
    in >> texts;
    if (texts > 64)
        return;
    for (quint32 t = 0; t < texts; ++t) {
        QString key;
        quint32 count = 0;
        in >> key >> count;
        if (count > 100000)
            break;
        QHash<QString, ScanRecord> &records = m_scanByText[key];
        for (quint32 i = 0; i < count; ++i) {
            QString styleKey;
            double aspect = 0.0;
            double nodes = 0.0;
            in >> styleKey >> aspect >> nodes;
            records.insert(styleKey, {aspect, nodes});
        }
    }
    if (in.status() != QDataStream::Ok) {
        m_scanByText.clear();
        return;
    }
    m_scanFolderSignature = folder;
    m_scanFamiliesHash = families;
}

void FontMatcherPlugin::saveScanCache() const
{
    QFile file(scanCachePath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return;
    QDataStream out(&file);
    out.setVersion(QDataStream::Qt_6_0);
    out << quint32(0x45544653u) << quint32(3);
    out << m_scanFolderSignature << m_scanFamiliesHash;
    out << quint32(m_scanByText.size());
    for (auto text = m_scanByText.constBegin(); text != m_scanByText.constEnd(); ++text) {
        const QHash<QString, ScanRecord> &records = text.value();
        out << text.key() << quint32(records.size());
        for (auto record = records.constBegin(); record != records.constEnd(); ++record)
            out << record.key() << record->aspect << record->nodesPerChar;
    }
}

void FontMatcherPlugin::loadShapeCache()
{
    if (m_shapesLoadTried)
        return;
    m_shapesLoadTried = true;
    const QString path = scanCachePath() + QStringLiteral(".shapes");
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return;
    QDataStream in(&file);
    in.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0;
    quint32 version = 0;
    in >> magic >> version;
    if (magic != 0x45544654u || version != 30)
        return;
    QByteArray folder;
    QByteArray families;
    in >> folder >> families;
    if (folder != m_scanFolderSignature || families != m_scanFamiliesHash)
        return; // Carpeta o fuentes cambiadas: el índice entero no vale.
    quint32 keys = 0;
    in >> keys;
    if (keys > 64)
        return;
    for (quint32 k = 0; k < keys; ++k) {
        QString key;
        quint32 count = 0;
        in >> key >> count;
        if (count > 10000)
            return;
        m_shapeOrder.append(key);
        QHash<QString, QByteArray> &shapes = m_shapesByKey[key];
        for (quint32 i = 0; i < count; ++i) {
            QString styleKey;
            QByteArray blob;
            in >> styleKey >> blob;
            shapes.insert(styleKey, blob);
        }
    }
    if (in.status() != QDataStream::Ok)
        m_shapesByKey.clear();
}

void FontMatcherPlugin::saveShapeCache() const
{
    const QString path = scanCachePath() + QStringLiteral(".shapes");
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return;
    QDataStream out(&file);
    out.setVersion(QDataStream::Qt_6_0);
    out << quint32(0x45544654u) << quint32(30);
    out << m_scanFolderSignature << m_scanFamiliesHash;
    out << quint32(m_shapesByKey.size());
    for (auto key = m_shapesByKey.constBegin(); key != m_shapesByKey.constEnd(); ++key) {
        const QHash<QString, QByteArray> &shapes = key.value();
        out << key.key() << quint32(shapes.size());
        for (auto shape = shapes.constBegin(); shape != shapes.constEnd(); ++shape)
            out << shape.key() << shape.value();
    }
}

void FontMatcherPlugin::clearExtraFonts()
{
    clearCrossStyleCache();
    for (int id : m_extraFontIds)
        QFontDatabase::removeApplicationFont(id);
    m_extraFontIds.clear();
    m_extraFamilyNames.clear();
    m_extraFiles = 0;
    m_extraFamilies = 0;
}

bool FontMatcherPlugin::setExtraFontDirectories(const QStringList &directories, QString *error)
{
    QElapsedTimer timer;
    timer.start();
    clearExtraFonts();
    m_extraDirs.clear();

    LoadedFonts loaded;
    QStringList problems;
    for (const QString &raw : directories) {
        const QString dir = QDir::cleanPath(raw.trimmed());
        if (dir.isEmpty())
            continue;
        if (!QFileInfo(dir).isDir()) {
            problems << tr("No existe la carpeta %1.").arg(QDir::toNativeSeparators(dir));
            continue;
        }
        const int before = loaded.files;
        loadFontDirectory(dir, &loaded);
        if (loaded.files == before) {
            problems << tr("%1 no tiene archivos .ttf, .otf ni .ttc.").arg(QDir::toNativeSeparators(dir));
            continue;
        }
        m_extraDirs << dir;
    }

    m_extraFontIds = loaded.ids;
    m_extraFiles = loaded.files;
    m_extraFamilies = loaded.families;
    // Nombres de familia que llegaron con las carpetas extra: sin esto,
    // una fuente del sistema (Arial) parecería «en línea» solo por estar
    // activa la carpeta online-fonts.
    m_extraFamilyNames.clear();
    {
        const QFontDatabase db;
        const QStringList all = db.families();
        for (const QString &fam : all) {
            if (loaded.familiesSet.contains(fam))
                m_extraFamilyNames.insert(fam);
        }
        if (m_extraFamilyNames.isEmpty()) {
            // Respaldo: familias de la carga con ids válidos.
            for (const QString &fam : loaded.familiesNames)
                m_extraFamilyNames.insert(fam);
        }
    }
    if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
        fprintf(stdout, "BIBLIOTECA: %d archivos, %d familias, %d carpetas, registro=%lld ms\n",
                m_extraFiles, m_extraFamilies, static_cast<int>(m_extraDirs.size()),
                static_cast<long long>(timer.elapsed()));

    if (!problems.isEmpty()) {
        if (error)
            *error = problems.join(QLatin1Char('\n'));
        return false;
    }
    return true;
}

FontMatchResponse FontMatcherPlugin::match(const FontMatchRequest &request)
{
    if (request.crossScript)
        return matchAcrossScripts(request);
    QElapsedTimer whole;
    whole.start();
    FontMatchResponse response;

    const QString text = normalizeMatchText(request.text);
    if (text.isEmpty()) {
        response.error = tr("Transcribe el texto del bloque para poder compararlo con las fuentes.");
        return response;
    }

    const int letterCount = std::count_if(
        text.cbegin(), text.cend(), [](QChar character) { return !character.isSpace(); });
    const bool cjk = usesCjkScript(text);
    const bool textHasSpaces = text.contains(QLatin1Char(' '));
    // Una columna vertical se gira igual que las candidatas para compararla
    // como un renglón horizontal.
    const QImage targetCrop = request.vertical ? rotateForVertical(request.crop) : request.crop;
    // Rótulo con relleno blanco y contorno grueso sobre fondo de color: la
    // escala de grises mezcla contorno y fondo y la forma comparada no es la
    // de las letras. La máscara de tinta clara interior deja solo las letras.
    QImage targetCoverage = coverageFromImage(targetCrop, letterCount);
    bool usedLightFill = false;
    QImage lightFillImage;
    QImage lightInk = et::detail::lightFillBinary(targetCrop, true);
    if (!lightInk.isNull()) {
        // Solo si la tinta clara ocupa una parte de verdad del recorte: en un
        // texto negro sobre papel blanco esta máscara solo vería los huecos
        // interiores de las letras (las contraformas de la O, la A...).
        qint64 ink = 0;
        for (int y = 0; y < lightInk.height(); ++y) {
            const uchar *row = lightInk.constScanLine(y);
            for (int x = 0; x < lightInk.width(); ++x)
                ink += row[x] == 0 ? 1 : 0;
        }
        const qint64 total = static_cast<qint64>(lightInk.width()) * lightInk.height();
        if (ink * 100 >= total * 12) {
            lightInk.invertPixels(); // tinta blanca (255) sobre fondo negro (0)
            lightFillImage = lightInk;
            usedLightFill = true;
        }
    }
    TextShapes target = analyzeCoverage(targetCoverage, kGlyphHeight, true, 170, cjk, letterCount);
    // El relleno claro puede activarse por error: sobre un fondo claro con
    // ruido, las motas que superan el umbral parecen relleno interior. Si la
    // lectura normal ya da una línea válida, se queda como objetivo y el
    // relleno claro se prueba como una variante más; solo se usa como objetivo
    // principal si la lectura normal no sirvió. Así el recorte original no se
    // pierde y una fuente de contorno fino sigue comparándose con su forma.
    if (!target.line.valid && !lightFillImage.isNull()) {
        targetCoverage = lightFillImage;
        target = analyzeCoverage(targetCoverage, kGlyphHeight, true, 170, cjk, letterCount);
        lightFillImage = QImage();
    }
    if (qEnvironmentVariableIsSet("ET_FONT_DEBUG") && target.line.valid)
        fprintf(stdout, "OBJETIVO aspecto=%.3f densidad=%.3f alto=%d trazos=%d\n",
                target.line.aspect, target.line.density, target.line.nativeHeight,
                static_cast<int>(target.runs.size()));
    if (!target.line.valid) {
        response.error = tr("El recorte no tiene trazos suficientes para comparar.");
        return response;
    }
    // Rotulación muy apretada: a 20 px las letras se tocan (o el signo de
    // exclamación se pega a la última letra) y la línea queda en menos trazos
    // que caracteres. Con un umbral de tinta más exigente se separan; solo se
    // cambia si de verdad aparecen más trazos.
    const int targetLetters = std::count_if(
        text.cbegin(), text.cend(), [](QChar character) { return character.isLetter(); });
    if (targetLetters >= 6 && target.runs.size() < 3) {
        const TextShapes tighter = analyzeCoverage(targetCoverage, kGlyphHeight, true, 225, cjk, letterCount);
        if (tighter.line.valid && tighter.runs.size() > target.runs.size())
            target = tighter;
    }
    // Variante sin contorno: si el recorte trae las letras engordadas por un
    // borde añadido con un editor, la tinta adelgazada recupera la forma de la
    // fuente. Cada candidata se compara contra las dos versiones y se queda la
    // mejor nota; el recorte original nunca se pierde.
    QVector<TextShapes> targetVariants;
    int lightFillHeight = 0;
    targetVariants.append(target);
    if (!lightFillImage.isNull()) {
        const TextShapes lightShapes =
            analyzeCoverage(lightFillImage, kGlyphHeight, true, 170, cjk, letterCount);
        if (lightShapes.line.valid && lightShapes.runs.size() >= 3) {
            targetVariants.append(lightShapes);
            lightFillHeight = lightShapes.line.nativeHeight;
        }
    }
    if (!usedLightFill && target.line.valid && target.line.nativeHeight >= 12) {
        const int radius = std::clamp(qRound(target.line.nativeHeight / 24.0), 1, 3);
        const QImage eroded = erodeInk(targetCoverage, radius);
        // Umbral alto para separar letras que el contorno unió por un puente
        // tenue; el núcleo de cada letra sigue por encima.
        const TextShapes thinner = analyzeCoverage(eroded, kGlyphHeight, true, 225, cjk, letterCount);
        if (thinner.line.valid)
            targetVariants.append(thinner);
    }
    // Relleno de color dentro de un contorno oscuro: probar la máscara de
    // saturación como variante. Se queda la mejor nota de todas las variantes
    // para cada candidata, así que el recorte original nunca pierde.
    if (!usedLightFill) {
        const QImage filled = coloredFillCoverage(targetCrop);
        if (!filled.isNull()) {
            const TextShapes filledShapes =
                analyzeCoverage(filled, kGlyphHeight, true, 170, cjk, letterCount);
            if (qEnvironmentVariableIsSet("ET_FONT_DEBUG"))
                fprintf(stdout, "RELLENO valido=%d trazos=%d\n", filledShapes.line.valid ? 1 : 0,
                        static_cast<int>(filledShapes.runs.size()));
            if (!qgetenv("ET_FONT_DUMP").isEmpty())
                filled.save(QString::fromLocal8Bit(qgetenv("ET_FONT_DUMP"))
                            + QStringLiteral("/target-fill.png"));
            if (filledShapes.line.valid && filledShapes.runs.size() >= 2)
                targetVariants.append(filledShapes);
        } else if (qEnvironmentVariableIsSet("ET_FONT_DEBUG")) {
            fprintf(stdout, "RELLENO descartado\n");
        }
    }
    // Relleno claro interior con contorno oscuro: blanco apagado o crema según
    // la viñeta. El umbral sale del propio recorte; si la máscara parece texto
    // se prueba como una variante más y cada candidata se queda con su mejor
    // nota, así que el recorte original nunca pierde.
    if (!usedLightFill) {
        int fillInk = 0;
        const QImage lightFilled = lightFillCoverage(targetCrop, &fillInk);
        if (qEnvironmentVariableIsSet("ET_FONT_DEBUG")) {
            const TextShapes probe = lightFilled.isNull()
                ? TextShapes()
                : analyzeCoverage(lightFilled, kGlyphHeight, true, 170, cjk, letterCount);
            fprintf(stdout, "RELLENO_CLARO tinta=%d%% valido=%d trazos=%d aspecto=%.2f\n", fillInk,
                    probe.line.valid ? 1 : 0, static_cast<int>(probe.runs.size()), probe.line.aspect);
        }
        if (!lightFilled.isNull()) {
            if (!qgetenv("ET_FONT_DUMP").isEmpty())
                lightFilled.save(QString::fromLocal8Bit(qgetenv("ET_FONT_DUMP"))
                                 + QStringLiteral("/target-lightfill.png"));
            const TextShapes lightShapes =
                analyzeCoverage(lightFilled, kGlyphHeight, true, 170, cjk, letterCount);
            if (lightShapes.line.valid && lightShapes.runs.size() >= 3) {
                targetVariants.append(lightShapes);
                lightFillHeight = lightShapes.line.nativeHeight;
            }
        }
    }

    auto report = [&request](int step, int total) {
        return !request.control || request.control->reportProgress(tr("Comparando fuentes"), step, total);
    };
    auto cancelledResponse = [&response] {
        response.cancelled = true;
        response.ok = false;
        response.candidates.clear();
        return response;
    };
    if (request.control && request.control->isCancelled())
        return cancelledResponse();

    QFontDatabase database;
    QElapsedTimer phase;
    phase.start();
    const QStringList families = database.families();
    if (qEnvironmentVariableIsSet("ET_FONT_DEBUG")) {
        for (const QString &family : families) {
            if (family.contains(QStringLiteral("Blambot"), Qt::CaseInsensitive)
                || family.contains(QStringLiteral("Digital"), Qt::CaseInsensitive)
                || family.contains(QStringLiteral("Wild Words"), Qt::CaseInsensitive)
                || family.contains(QStringLiteral("Bungee"), Qt::CaseInsensitive)
                || family.contains(QStringLiteral("Baloo"), Qt::CaseInsensitive)
                || family.contains(QStringLiteral("Fredoka"), Qt::CaseInsensitive))
                fprintf(stdout, "FAMILIA %s\n", qPrintable(family));
        }
    }

    // Con carpeta propia se reutilizan las medidas ya hechas para este texto
    // (proporción y nodos por estilo): son las mismas en cada sugerencia y en
    // cada arranque. El índice se tira entero si cambia la carpeta o la lista
    // de familias.
    const bool useCache = !m_extraDirs.isEmpty()
        && !qEnvironmentVariableIsSet("ET_FONT_NO_CACHE");
    QString textKey;
    QHash<QString, ScanRecord> cachedRecords;
    if (useCache) {
        loadScanCache();
        const QByteArray folderNow = folderSignature(m_extraDirs);
        const QByteArray familiesNow = familiesSignature(families);
        if (folderNow != m_scanFolderSignature || familiesNow != m_scanFamiliesHash) {
            m_scanByText.clear();
            m_scanFolderSignature = folderNow;
            m_scanFamiliesHash = familiesNow;
            m_scanDirty = true;
        }
        const QString cacheText = request.vertical ? text + QStringLiteral("|vertical") : text;
        textKey = QString::fromLatin1(textSignature(cacheText).toHex());
        cachedRecords = m_scanByText.value(textKey);
    }
    if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
        fprintf(stdout, "TIEMPO familias: %lld ms, %d\n",
                static_cast<long long>(phase.elapsed()), static_cast<int>(families.size()));

    // Prefiltro sin rasterizar: descarta estilos cuya proporción de texto no
    // puede corresponder al recorte. Medir el ancho real de la misma cadena
    // es casi gratis y evita comparar cientos de fuentes imposibles.
    struct Entry {
        QString family;
        QString style;
        double ratioError = 0.0;
        /// Proporción propia de la fuente, para guardarla en el índice.
        double measuredAspect = 0.0;
        /// Nodos de contorno por carácter: señal de clase, no de parecido.
        double nodesPerChar = 0.0;
        /// La proporción entra en la ventana admisible y pasa al comparador.
        bool inWindow = false;
        /// Los valores vienen del índice: no se creó ninguna fuente para él.
        bool cached = false;
    };
    // Caracteres únicos: la cobertura se consulta una vez por estilo y letra
    // distinta, no una vez por letra escrita.
    QString uniqueChars;
    for (const QChar ch : text) {
        if (!ch.isSpace() && !uniqueChars.contains(ch))
            uniqueChars.append(ch);
    }
    QVector<uint> uniqueCodePoints;
    for (uint codePoint : text.toUcs4()) {
        if (QChar::isSpace(static_cast<char32_t>(codePoint)))
            continue;
        if (!uniqueCodePoints.contains(codePoint))
            uniqueCodePoints.append(codePoint);
    }

    // Una familia no depende de otra: el barrido va por familias en paralelo y
    // cada una guarda su lista. Al unirlas en el mismo orden, el resultado es
    // idéntico al de un solo hilo.
    std::vector<std::vector<Entry>> perFamily(families.size());
    parallelFor(families.size(), [&](size_t begin, size_t end) {
        for (size_t raw = begin; raw < end; ++raw) {
            const QString &family = families.at(static_cast<int>(raw));
            if (family.isEmpty() || isIconFamily(family) || isGenericFamily(family))
                continue;
            const bool isCatalog = m_catalogFamilies.contains(family);
            const bool isOnline = m_extraFamilyNames.contains(family);
            if (m_onlineOnly && !isOnline)
                continue;
            if (isCatalog && !m_catalogEnabled)
                continue;
            std::vector<Entry> &out = perFamily[raw];
            int accepted = 0;
            for (const QString &style : database.styles(family)) {
                // Una familia con muchos estilos (Light Italic, Semibold Italic,
                // Bold Italic...) tiene que poder comparar el estilo exacto: con
                // el corte en 4 se quedaba fuera y la familia no se reconocía.
                if (accepted >= 16)
                    break;
                if (useCache) {
                    const auto hit = cachedRecords.constFind(scanKey(family, style));
                    if (hit != cachedRecords.constEnd()) {
                        // Ya medido para este texto: ni fuente ni trazado. La
                        // proporción guardada es la de la fuente; la ventana se
                        // calcula ahora contra ESTE recorte, no contra el que
                        // se usó la primera vez.
                        double error = 1e9;
                        bool inWindow = false;
                        if (hit->aspect >= 0.2 && target.line.aspect > 0.0) {
                            error = std::abs(std::log(hit->aspect / target.line.aspect));
                            inWindow = error <= std::log(kAspectWindow);
                        }
                        const bool probed = probedFamily(family);
                        if (probed)
                            fprintf(stdout, "PRE %-22s %-14s aspecto=%.2f objetivo=%.2f error=%.3f (índice)%s\n",
                                    qPrintable(family), qPrintable(style), hit->aspect,
                                    target.line.aspect, error, inWindow ? "" : " (fuera)");
                        Entry entry;
                        entry.family = family;
                        entry.style = style;
                        entry.ratioError = error;
                        entry.measuredAspect = hit->aspect;
                        entry.nodesPerChar = hit->nodesPerChar;
                        entry.inWindow = inWindow;
                        entry.cached = true;
                        out.push_back(entry);
                        if (inWindow)
                            ++accepted;
                        continue;
                    }
                }
                if (!database.isSmoothlyScalable(family, style))
                    continue;
                // A 12 pt el redondeo de las métricas desvía la proporción y
                // puede descartar el estilo correcto: se mide a gran tamaño.
                QFont font = database.font(family, style, 12);
                font.setPixelSize(64);
                const bool probed = probedFamily(family);
                if (!fontHasGlyphs(font, uniqueCodePoints, uniqueChars)) {
                    if (probed)
                        fprintf(stdout, "PRE %-22s %-14s descartada: falta algún glifo\n",
                                qPrintable(family), qPrintable(style));
                    continue; // No comparar sustituciones de glifos de otra fuente.
                }
                const QFontMetricsF metrics(font);
                const QRectF ink = metrics.tightBoundingRect(text);
                double aspect = 0.0;
                double error = 0.0;
                bool inWindow = false;
                if (ink.height() >= 1.0) {
                    aspect = ink.width() / ink.height();
                    if (aspect >= 0.2) {
                        error = std::abs(std::log(aspect / target.line.aspect));
                        inWindow = error <= std::log(kAspectWindow);
                    }
                }
                if (probed) {
                    QFont resolved = database.font(family, style, 12);
                    fprintf(stdout, "PRE %-22s %-14s aspecto=%.2f objetivo=%.2f error=%.3f resuelto=%s/%s%s\n",
                            qPrintable(family), qPrintable(style), aspect, target.line.aspect, error,
                            qPrintable(resolved.family()), qPrintable(resolved.styleName()),
                            inWindow ? "" : " (fuera)");
                }
                Entry entry;
                entry.family = family;
                entry.style = style;
                entry.ratioError = error;
                entry.measuredAspect = aspect;
                entry.inWindow = inWindow;
                out.push_back(entry);
                if (inWindow)
                    ++accepted;
            }
        }
    });
    std::vector<Entry> entries;
    entries.reserve(families.size() * 4);
    for (const std::vector<Entry> &list : perFamily)
        entries.insert(entries.end(), list.begin(), list.end());

    if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
        fprintf(stdout, "TIEMPO barrido: %lld ms, %d estilos\n",
                static_cast<long long>(phase.restart()), static_cast<int>(entries.size()));

    // Escala del texto: nodos de contorno por carácter de todo lo examinado.
    // Trazar cada estilo es la parte más cara del prefiltro, así que se hace en
    // paralelo; la mediana necesita la población completa para no mover el
    // umbral de clase y, con él, la lista de candidatas. En CJK el filtro de
    // clase no se usa y trazar cada ideograma sería caro: se omite.
    if (!cjk) {
        parallelFor(entries.size(), [&](size_t begin, size_t end) {
            for (size_t index = begin; index < end; ++index) {
                if (entries[index].cached)
                    continue; // Ya trae sus nodos del índice.
                const int nodes = outlineStats(entries[index].family, entries[index].style, text).nodes;
                entries[index].nodesPerChar = static_cast<double>(nodes)
                    / std::max(1, static_cast<int>(text.size()));
            }
        });
    }
    if (useCache) {
        QHash<QString, ScanRecord> &records = m_scanByText[textKey];
        for (const Entry &entry : entries) {
            if (entry.cached)
                continue;
            records.insert(scanKey(entry.family, entry.style),
                           {entry.measuredAspect, entry.nodesPerChar});
            m_scanDirty = true;
        }
        if (m_scanDirty)
            saveScanCache();
    }
    // La referencia de clase son las fuentes del sistema, no el catálogo. El
    // catálogo incluido y la biblioteca del usuario son de rotulación por
    // origen: al entrar en la mediana subían el umbral y dejaban fuera a
    // Comic Sans MS o Comic Neue, justo las que el filtro debe conservar.
    double classThreshold = 0.0;
    if (!cjk) {
        QVector<double> scaleNodes;
        scaleNodes.reserve(static_cast<int>(entries.size()));
        for (const Entry &entry : entries) {
            if (m_catalogFamilies.contains(entry.family) || m_extraFamilyNames.contains(entry.family))
                continue;
            scaleNodes.append(entry.nodesPerChar);
        }
        if (scaleNodes.size() < 20)
            scaleNodes.clear();
        if (scaleNodes.isEmpty()) {
            for (const Entry &entry : entries)
                scaleNodes.append(entry.nodesPerChar);
        }
        if (scaleNodes.size() >= 20)
            classThreshold = median(scaleNodes) * kLetteringNodesRatio;
    }

    if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
        fprintf(stdout, "TIEMPO prefiltro: %lld ms, %d familias, %d estilos\n",
                static_cast<long long>(phase.restart()), static_cast<int>(families.size()),
                static_cast<int>(entries.size()));

    entries.erase(std::remove_if(entries.begin(), entries.end(),
                                 [](const Entry &entry) { return !entry.inWindow; }),
                  entries.end());
    std::sort(entries.begin(), entries.end(),
              [](const Entry &a, const Entry &b) { return a.ratioError < b.ratioError; });
    int renderInkHeight = std::clamp(target.line.nativeHeight, 10, 96);
    // El relleno claro mide la altura real de las letras sin el contorno: si
    // esa variante es válida, las candidatas se rasterizan a esa altura para
    // comparar el mismo cuerpo y la misma separación entre letras.
    if (lightFillHeight > 0 && lightFillHeight < renderInkHeight)
        renderInkHeight = std::clamp(lightFillHeight, 10, 96);
    // Primero se comparan los estilos con proporción más parecida. Si con
    // ellos no se llega a una coincidencia fiable, se comparan también los
    // demás: las fuentes raras suelen quedar fuera de esa primera lista.
    const size_t firstPass = std::min(entries.size(),
                                      static_cast<size_t>(kCandidateBudget));

    if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
        fprintf(stdout, "TARGET peso=%.3f incl=%.3f aspecto=%.2f trazos=%d umbral=%.1f\n",
                target.stats.weight, target.stats.slant, target.line.aspect,
                static_cast<int>(target.runs.size()), classThreshold);
    if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
        fprintf(stdout, "TIEMPO nodos: %lld ms, %d estilos\n",
                static_cast<long long>(phase.restart()), static_cast<int>(entries.size()));

    struct Hit {
        QString family;
        QString style;
        InkShape line;
        double score = 0.0;
        double lineScore = 0.0;
        double glyphScore = -1.0;
        TextStats stats;
        /// Grosor del objetivo de la variante que dio la mejor nota.
        double targetWeight = 0.0;
        bool lettering = false;
    };
    std::vector<Hit> hits;
    hits.reserve(entries.size());

    if (qEnvironmentVariableIsSet("ET_FONT_DEBUG"))
        fprintf(stdout, "DBG trazos=%d\n", target.runs.size());

    const QString dumpDir = QString::fromLocal8Bit(qgetenv("ET_FONT_DUMP"));
    if (!dumpDir.isEmpty()) {
        targetCoverage.save(dumpDir + QStringLiteral("/target-coverage.png"));
        target.line.coverage.save(dumpDir + QStringLiteral("/target-line.png"));
    }

    // Formas ya calculadas para este texto y este cuerpo: si están, el bucle no
    // rasteriza nada y solo compara contra el recorte.
    // La nota de cada estilo depende del recorte, no solo del texto: el índice
    // guarda la forma y la nota contra este mismo recorte. Sin la huella, dos
    // imágenes con la misma frase reutilizarían la nota de la otra.
    const QByteArray targetHash = QCryptographicHash::hash(
        QByteArray(reinterpret_cast<const char *>(target.line.coverage.constBits()),
                   int(target.line.coverage.sizeInBytes())),
        QCryptographicHash::Sha1);
    const QString shapesKey = textKey + QLatin1Char('|') + QString::number(renderInkHeight)
                              + QLatin1Char('|') + QString::fromLatin1(targetHash.toHex());
    QHash<QString, QByteArray> cachedHits;
    if (useCache) {
        loadShapeCache();
        if (!m_shapesByKey.contains(shapesKey)) {
            // Índice acotado: al entrar un texto nuevo sale el más antiguo.
            m_shapeOrder.append(shapesKey);
            while (m_shapeOrder.size() > 24) {
                m_shapesByKey.remove(m_shapeOrder.takeFirst());
            }
        }
        cachedHits = m_shapesByKey.value(shapesKey);
    }
    std::vector<QByteArray> freshHits(entries.size());

    // `slots` es palabra reservada de Qt: el vector se llama `measured`.
    struct Measured {
        bool ok = false;
        Hit hit;
        double aspect = 0.0;
    };
    std::vector<Measured> measured(entries.size());
    std::atomic<bool> workerCancelled{false};
    const int total = static_cast<int>(entries.size());

    // Resultado de comparar una candidata ya rasterizada con el objetivo y sus
    // variantes (contorno, relleno de color...).
    struct CandidateEval {
        bool ok = false;
        double score = -1.0;
        double lineScore = 0.0;
        double glyphScore = -1.0;
        double referenceWeight = 0.0;
        double aspect = 0.0;
        TextShapes shapes;
    };
    // Rasterizar a la altura real del recorte: comparar una muestra nítida
    // grande contra una copia ampliada de 21 px mide el desenfoque, no la
    // tipografía.
    const auto evaluateCandidate = [&](const Entry &entry,
                                       const RenderedCandidate &renderedCand) {
        CandidateEval result;
        const QImage rendered = renderedCand.image;
        if (rendered.isNull())
            return result;
        const QImage candidateCoverage = coverageFromImage(rendered, letterCount);
        const TextShapes candidate = analyzeCoverage(candidateCoverage, kGlyphHeight,
                                                    false, 170, cjk, letterCount);
        if (!dumpDir.isEmpty() && probedFamily(entry.family)) {
            candidateCoverage.save(dumpDir + QStringLiteral("/cand-%1-%2-coverage.png")
                .arg(entry.family, entry.style));
            candidate.line.coverage.save(dumpDir + QStringLiteral("/cand-%1-%2-line.png")
                .arg(entry.family, entry.style));
        }
        if (!candidate.line.valid) {
            if (probedFamily(entry.family))
                fprintf(stdout, "POST %-22s %-14s sin linea\n",
                        qPrintable(entry.family), qPrintable(entry.style));
            return result;
        }

        // La letra manda: la forma de cada trazo, ya alineada en orden,
        // es lo que distingue una tipografía de otra. La línea solo
        // desempata, y se descarta si la proporción global difiere.
        // La línea nunca se descarta: si la proporción global no coincide,
        // eso es precisamente prueba de que la familia no es la misma. Al
        // ignorarla, una forma de trazos parecida puntuaba como fiable
        // aunque la línea entera fuera distinta.
        double score = -1.0;
        double lineScore = 0.0;
        double glyphScore = -1.0;
        double referenceWeight = target.stats.weight;
        const double gScore = glyphGuidedScore(targetCoverage, candidateCoverage,
                                                renderedCand.glyphBoxes, rendered.size());
        double nScore = -1.0;
        if (target.contourNodes > 0.0 && candidate.contourNodes > 0.0) {
            const double ratio = target.contourNodes / candidate.contourNodes;
            nScore = std::exp(-0.5 * std::abs(std::log(ratio)));
        }
        for (int variantIndex = 0; variantIndex < targetVariants.size(); ++variantIndex) {
            const TextShapes &variant = targetVariants.at(variantIndex);
            const bool relaxed = variant.splitFromConnected;
            const double variantLine = compareShapes(variant.line, candidate.line, relaxed);
            const double variantGlyphs = alignRuns(variant.runs, candidate.runs, relaxed);
            double lineWeight = 0.15;
            // Con rótulos cortos (onomatopeyas, títulos de dos o tres
            // letras) hay muy pocos glifos y a veces se tocan: la forma de
            // la línea completa lleva más información que la media de dos
            // o tres trazos.
            if (targetLetters < 12)
                lineWeight = target.line.nativeHeight < 28 ? 0.60 : 0.45;
            // En CJK la forma de cada glifo manda: el espaciado entre
            // ideogramas cambia con el cuerpo y con el recorte, así que la
            // línea completa solo desempata. Si el alineamiento por glifos
            // es flojo (trazos partidos, texto pequeño) pero la línea
            // completa coincide con claridad, la línea pesa más.
            if (cjk) {
                lineWeight = targetLetters < 12 ? 0.25 : 0.15;
                if (variantGlyphs >= 0.80)
                    lineWeight = targetLetters < 12 ? 0.15 : 0.10;
                else if (variantLine >= 0.85)
                    lineWeight = targetLetters < 12 ? 0.70 : 0.50;
            }
            // Si el contorno unió letras, el alineamiento por glifos no
            // puede corresponder (el recorte tiene menos tramos que el
            // texto). Ahí manda la forma de la línea completa, que sí
            // conserva la secuencia de letras.
            const bool mergedRuns = variant.runs.size() * 2 < candidate.runs.size()
                && variantGlyphs < 0.40;
            double variantScore = mergedRuns || variantGlyphs < 0.0
                ? variantLine
                : (1.0 - lineWeight) * variantGlyphs + lineWeight * variantLine;
            // Puntuación guiada por glifo (posiciones reales del candidato):
            // mezcla ligera para no dominar; útil cuando los trazos están conectados.
            if (gScore >= 0.0) {
                const double mix = (targetLetters < 12 ? 0.25 : 0.20);
                variantScore = (1.0 - mix) * variantScore + mix * gScore;
            }
            if (nScore >= 0.0 && !cjk) {
                variantScore = 0.92 * variantScore + 0.08 * nScore;
            }
            if (probedFamily(entry.family))
                fprintf(stdout,
                        "VAR %-22s %-14s #%d line=%.3f glyphs=%.3f score=%.3f asp=%.2f/%.2f den=%.2f/%.2f h=%d/%d runs=%d/%d\n",
                        qPrintable(entry.family), qPrintable(entry.style), variantIndex,
                        variantLine, variantGlyphs, variantScore, variant.line.aspect,
                        candidate.line.aspect, variant.line.density, candidate.line.density,
                        variant.line.nativeHeight, candidate.line.nativeHeight,
                        static_cast<int>(variant.runs.size()),
                        static_cast<int>(candidate.runs.size()));
            if (variantScore > score) {
                score = variantScore;
                lineScore = variantLine;
                glyphScore = variantGlyphs;
                referenceWeight = variant.stats.weight;
            }
        }

        result.ok = true;
        result.score = score;
        result.lineScore = lineScore;
        result.glyphScore = glyphScore;
        result.referenceWeight = referenceWeight;
        result.aspect = candidate.line.aspect;
        result.shapes = candidate;
        return result;
    };
    const auto recordFor = [&](const Entry &entry, const CandidateEval &best) {
        HitRecord record;
        record.ok = true;
        record.score = best.score;
        record.lineScore = best.lineScore;
        record.glyphScore = best.glyphScore;
        record.aspect = best.aspect;
        record.weight = best.shapes.stats.weight;
        record.slant = best.shapes.stats.slant;
        record.statsValid = best.shapes.stats.valid;
        record.lettering = entry.nodesPerChar >= classThreshold;
        record.targetWeight = best.referenceWeight;
        record.line = best.shapes.line;
        return record;
    };
    const auto hitFor = [](const Entry &entry, const HitRecord &record) {
        Hit hit;
        hit.family = entry.family;
        hit.style = entry.style;
        hit.line = record.line;
        hit.score = record.score;
        hit.lineScore = record.lineScore;
        hit.glyphScore = record.glyphScore;
        hit.stats.slant = record.slant;
        hit.stats.weight = record.weight;
        hit.stats.valid = record.statsValid;
        hit.targetWeight = record.targetWeight;
        hit.lettering = record.lettering;
        return hit;
    };
    // En paralelo: cada estilo se rasteriza y se compara sin tocar a los demás.
    // Cada hilo escribe su propio hueco y los resultados se unen en el mismo
    // orden, así que el ranking no cambia respecto a un solo hilo.
    const auto evaluateEntries = [&](size_t begin, size_t end) {
        for (size_t raw = begin; raw < end; ++raw) {
            if (workerCancelled.load(std::memory_order_relaxed))
                return;
            const int index = static_cast<int>(raw);
            if (index % 16 == 0 && !report(index, total)) {
                workerCancelled.store(true, std::memory_order_relaxed);
                return;
            }
            const Entry &entry = entries.at(index);
            if (probedFamily(entry.family))
                fprintf(stdout, "LOOP %-22s %-14s err=%.3f\n", qPrintable(entry.family),
                        qPrintable(entry.style), entry.ratioError);

            // Si este estilo ya se midió para el mismo texto y cuerpo, se
            // reutiliza su forma y sus notas: ni fuente ni píxeles.
            const QString styleKey = scanKey(entry.family, entry.style);
            HitRecord record;
            const QByteArray known = cachedHits.value(styleKey);
            if (known.isEmpty() || !decodeHit(known, &record)) {
                const CandidateEval best = evaluateCandidate(
                    entry, renderCandidateWithGlyphs(entry.family, entry.style, text,
                                                     renderInkHeight, request.vertical));
                if (!best.ok)
                    continue;
                record = recordFor(entry, best);
                freshHits[raw] = encodeHit(record);
            }

            if (probedFamily(entry.family))
                fprintf(stdout, "PROBE %-22s %-14s line=%.3f glyphs=%.3f score=%.3f\n",
                        qPrintable(entry.family), qPrintable(entry.style), record.lineScore,
                        record.glyphScore, record.score);
            if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
                fprintf(stdout, "STATS %-28s %-18s peso=%.3f incl=%.3f nodos=%.1f umbral=%.1f rotulacion=%d\n",
                        qPrintable(entry.family), qPrintable(entry.style), record.weight,
                        record.slant, entry.nodesPerChar, classThreshold,
                        record.lettering ? 1 : 0);

            measured[index].hit = hitFor(entry, record);
            measured[index].aspect = record.aspect;
            measured[index].ok = true;
        }
    };
    parallelFor(firstPass, [&](size_t begin, size_t end) { evaluateEntries(begin, end); });
    if (workerCancelled.load())
        return cancelledResponse();
    if (firstPass < entries.size()) {
        double bestSoFar = 0.0;
        for (size_t index = 0; index < firstPass; ++index) {
            if (measured[index].ok)
                bestSoFar = std::max(bestSoFar, measured[index].hit.score);
        }
        // Sin una coincidencia clara (o sin ninguna candidata) se compara el
        // resto del catálogo. Las fuentes de fantasía y las de proporción
        // atípica suelen estar más allá de los 800 estilos más probables.
        if (bestSoFar < kReliableScore) {
            const size_t rest = entries.size() - firstPass;
            if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
                fprintf(stdout, "SEGUNDA PASADA: mejor=%.3f, %d estilos restantes\n",
                        bestSoFar, static_cast<int>(rest));
            parallelFor(rest, [&](size_t begin, size_t end) {
                evaluateEntries(firstPass + begin, firstPass + end);
            });
            if (workerCancelled.load())
                return cancelledResponse();
        }
    }

    // Espacios: si el texto lleva espacios, se evalúan también las mejores
    // candidatas con los espacios suprimidos (palabras pegadas) y se toma la
    // mejor nota. Una línea con los espacios correctos no puede puntuar por
    // debajo de la misma línea sin espacios; el espacio solo puede sumar. Se
    // hace tras el bucle y solo sobre las candidatas mejor situadas (las que
    // pueden cambiar el primer puesto), para no duplicar el trabajo de todo el
    // catálogo.
    if (textHasSpaces && !request.vertical && !cjk) {
        constexpr int kSpaceRetry = 48;
        std::vector<int> retry;
        for (size_t i = 0; i < measured.size(); ++i) {
            if (measured[i].ok)
                retry.push_back(static_cast<int>(i));
        }
        std::sort(retry.begin(), retry.end(), [&](int a, int b) {
            return measured[a].hit.score > measured[b].hit.score;
        });
        if (retry.size() > static_cast<size_t>(kSpaceRetry))
            retry.resize(static_cast<size_t>(kSpaceRetry));
        QString joinedText = text;
        joinedText.remove(QLatin1Char(' '));
        parallelFor(retry.size(), [&](size_t begin, size_t end) {
            for (size_t r = begin; r < end; ++r) {
                const int index = retry.at(r);
                const Entry &entry = entries.at(index);
                // El texto pegado puede ser más estrecho que el recorte (si el
                // OCR partió palabras: "FI N ISH ED") o más ancho (si sobra un
                // espacio): se prueba en los dos sentidos y solo suma si mejora.
                const CandidateEval tight = evaluateCandidate(
                    entry, renderCandidateWithGlyphs(entry.family, entry.style, joinedText,
                                                     renderInkHeight, request.vertical));
                if (probedFamily(entry.family))
                    fprintf(stdout, "VARSP %-22s %-14s normal=%.3f pegada=%.3f asp=%.2f/%.2f\n",
                            qPrintable(entry.family), qPrintable(entry.style),
                            measured[index].hit.score, tight.score, measured[index].aspect,
                            tight.aspect);
                if (!tight.ok || tight.score <= measured[index].hit.score)
                    continue;
                HitRecord record = recordFor(entry, tight);
                freshHits[index] = encodeHit(record);
                measured[index].hit = hitFor(entry, record);
                measured[index].aspect = record.aspect;
            }
        });
        if (workerCancelled.load())
            return cancelledResponse();
    }
    if (useCache) {
        QHash<QString, QByteArray> &records = m_shapesByKey[shapesKey];
        for (size_t index = 0; index < freshHits.size(); ++index) {
            if (freshHits[index].isEmpty())
                continue;
            records.insert(scanKey(entries[index].family, entries[index].style),
                           freshHits[index]);
            m_shapesDirty = true;
        }
        if (m_shapesDirty)
            saveShapeCache();
    }
    for (const Measured &result : measured) {
        if (result.ok)
            hits.push_back(result.hit);
    }

    if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
        fprintf(stdout, "TIEMPO rasterizado: %lld ms, %d estilos\n",
                static_cast<long long>(phase.elapsed()), static_cast<int>(entries.size()));

    if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
        fprintf(stdout, "TIEMPO comparador: %lld ms\n", static_cast<long long>(whole.elapsed()));

    std::sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) { return a.score > b.score; });

    if (qEnvironmentVariableIsSet("ET_FONT_DEBUG")) {
        const size_t dump = std::min<size_t>(hits.size(), 60);
        for (size_t i = 0; i < dump; ++i)
            fprintf(stdout, "DBG %02zu %-28s %-18s %.4f (linea %.4f, glifos %.4f)\n", i + 1,
                    qPrintable(hits[i].family), qPrintable(hits[i].style), hits[i].score,
                    hits[i].lineScore, hits[i].glyphScore);
        fflush(stdout);
    }

    // Cuando la mejor puntuación no alcanza el umbral se devuelven igualmente
    // las más cercanas marcadas como no fiables: así se distingue «no se
    // parece a ninguna» de «el comparador no respondió».
    if (hits.empty()) {
        response.ok = true;
        return response;
    }

    // Primero la clase. Se proponen solo muestras que se comportan como
    // rotulación (base irregular o grosor desigual) y, dentro de ellas, las que
    // coinciden con el recorte en inclinación, ancho y grosor. El orden final
    // lo sigue decidiendo el comparador de forma: aquí no se toca su métrica.
    //
    // Los niveles se relajan en este orden y solo cuando quedan menos de
    // kMinimumClassSet candidatas: soltar el grosor (una mano puede no tener el
    // corte exacto instalado, como Unmasked BB sin negrita), luego la clase, y
    // por último devolver la lista completa. Nunca se devuelve vacío.
    const auto slantFits = [&](const Hit &hit) {
        return hit.stats.valid && target.stats.valid
            && std::abs(hit.stats.slant - target.stats.slant) <= kSlantTolerance;
    };
    const auto weightFits = [&](const Hit &hit) {
        const double referenceWeight = hit.targetWeight > 0.0 ? hit.targetWeight
                                                              : target.stats.weight;
        if (!hit.stats.valid || !target.stats.valid || referenceWeight <= 0.0)
            return true;
        const double ratio = hit.stats.weight / referenceWeight;
        return ratio >= kWeightRatioLow && ratio <= kWeightRatioHigh;
    };
    const auto widthFits = [&](const Hit &hit) {
        if (!hit.line.valid || !target.line.valid)
            return false;
        const double ratio = std::max(hit.line.aspect, target.line.aspect)
                           / std::min(hit.line.aspect, target.line.aspect);
        return ratio <= kWidthTolerance;
    };
    const auto passesTier = [&](const Hit &hit, int tier) {
        if (cjk)
            return true; // En CJK manda la forma; no hay clase latina que filtrar.
        if (tier < 3 && !hit.lettering)
            return false;
        if (tier >= 2)
            return true; // Solo la clase.
        return slantFits(hit) && widthFits(hit) && (tier >= 1 || weightFits(hit));
    };

    // El corte relativo se calcula dentro de cada nivel: si se tomara de la
    // mejor grotesca, su puntuación dejaría fuera a toda la clase de rotulación
    // y el filtro se anularía justo en los bloques donde hace falta.
    // Si la comparación ya encontró una coincidencia clara, no hay deriva que
    // corregir: el filtro de clase solo actúa cuando el orden por forma está
    // llenándose de fuentes que no son de rotulación (es decir, casi siempre en
    // un cómic real, donde nada llega al umbral). En recortes muy pequeños
    // (menos de 28 px de alto real) una grotesca de sistema puede adelantarse
    // por unas centésimas a la manuscrita correcta; ahí se sigue prefiriendo
    // la clase de rotulación salvo que la coincidencia sea inequívoca.
    const bool confident = cjk
        || (hits.front().score >= 0.75
            && (hits.front().lettering || target.line.nativeHeight >= 28
                || hits.front().score >= 0.86));

    QVector<const Hit *> pool;
    int chosenTier = 3;
    for (int tier = confident ? 3 : 0; tier <= 3; ++tier) {
        QVector<const Hit *> strict;
        double best = 0.0;
        for (const Hit &hit : hits) {
            if (passesTier(hit, tier) && hit.score > best)
                best = hit.score;
        }
        const double cutoff = std::max(kMinimumScore, best * kRelativeMargin);
        for (const Hit &hit : hits) {
            if (hit.score < cutoff)
                break;
            if (passesTier(hit, tier))
                strict.append(&hit);
        }
        if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
            fprintf(stdout, "NIVEL %d mejor=%.3f corte=%.3f clase=%d\n", tier, best, cutoff,
                    static_cast<int>(strict.size()));

        // Los atributos se comprueban primero, pero si dejan la clase casi
        // vacía se relajan antes que encoger el conjunto: a 20 px la
        // inclinación y el grosor estimados no son precisos.
        if (tier < 2 && strict.size() < kMinimumClassSet)
            continue;
        if (tier == 2 && strict.isEmpty())
            continue; // Clase vacía: se usa el ranking completo, sin fingir una clase.

        pool = strict;
        chosenTier = tier;
        if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
            fprintf(stdout, "CORTE %.3f\n", cutoff);
        break;
    }
    // La clase va delante y el resto del ranking detrás, hasta que la lista
    // tenga sus cinco candidatas. Así el filtro prioriza en vez de recortar y
    // el top 5 siempre existe, aunque la clase tenga solo tres o cuatro. No se
    // completa con grotescas: en un cómic una fuente de sistema genérica no es
    // una respuesta útil y tapa a las de rotulación.
    if (pool.size() < kMinimumCandidates) {
        for (const Hit &hit : hits) {
            if (pool.size() >= kMinimumCandidates)
                break;
            if (std::find(pool.begin(), pool.end(), &hit) == pool.end())
                pool.append(&hit);
        }
    }
    // Las fuentes propias (biblioteca del usuario y catálogo incluido) no
    // necesitan el filtro de clase: son de rotulación por origen y la fuente
    // real puede quedar fuera del conjunto estimado. Las de sistema sí lo
    // necesitan, para no proponer Arial o Tahoma en un cómic. Solo se suman
    // las que tienen un parecido razonable: así las de estilo onomatopeya del
    // catálogo entran en la lista en vez de quedar sepultadas tras veinte
    // fuentes de sistema.
    const double ownCutoff = std::max(0.22, hits.front().score * 0.55);
    for (const Hit &hit : hits) {
        if (hit.score < ownCutoff)
            break;
        if (!m_catalogFamilies.contains(hit.family) && !m_extraFamilyNames.contains(hit.family))
            continue;
        if (std::find(pool.begin(), pool.end(), &hit) == pool.end())
            pool.append(&hit);
    }
    // Por debajo del umbral el filtro de clase evita proponer Arial o Tahoma.
    // Por encima, el parecido ya es evidencia: una fuente de sistema que dibuja
    // el texto a >=60% pasa por delante de la clase. Así una página de novela
    // en Lucida no se queda en una manuscrita que se parece menos.
    // Una grotesca de sistema solo entra por parecido claro si la clase no
    // tiene ya una candidata por encima de ese mismo umbral. Si la clase la
    // tiene (un bocadillo de cómic real), la grotesca es un falso positivo de
    // la media de glifos y no debe proponerse.
    double classBest = 0.0;
    for (const Hit *hit : pool)
        classBest = std::max(classBest, hit->score);
    QVector<const Hit *> clearMatches;
    if (classBest < 0.60) {
        for (const Hit &hit : hits) {
            if (hit.score < 0.60)
                break;
            if (std::find(pool.begin(), pool.end(), &hit) == pool.end())
                clearMatches.append(&hit);
        }
    }
    for (int index = clearMatches.size() - 1; index >= 0; --index)
        pool.prepend(clearMatches.at(index));
    // Mezcla por nota, conservando el orden relativo en los empates: la clase
    // ya no tapa a las propias con buena puntuación. El primer puesto sigue
    // siendo el mejor del conjunto.
    std::stable_sort(pool.begin(), pool.end(), [](const Hit *a, const Hit *b) {
        return a->score > b->score;
    });
    // La lista se devuelve ordenada por nota: el primer puesto debe ser el
    // mejor del conjunto elegido, no el primero que entró en la clase. Si hay
    // empate (habitual: una grotesca de sistema copia la métrica y la nota
    // cuadra), gana la fuente de rotulación: la biblioteca del usuario o el
    // catálogo.
    if (pool.size() > 1) {
        double topScore = 0.0;
        for (const Hit *hit : pool)
            topScore = std::max(topScore, hit->score);
        const Hit *best = nullptr;
        bool bestOwn = false;
        for (const Hit *hit : pool) {
            if (hit->score < topScore - 0.005)
                continue;
            const bool own = m_catalogFamilies.contains(hit->family)
                             || m_extraFamilyNames.contains(hit->family);
            if (!best || (own && !bestOwn)) {
                best = hit;
                bestOwn = own;
            }
        }
        if (best && best != pool.first())
            std::iter_swap(pool.begin(), std::find(pool.begin(), pool.end(), best));
    }
    if (qEnvironmentVariableIsSet("ET_FONT_STATS"))
        fprintf(stdout, "TIER %d candidatas=%d umbral=%.1f\n", chosenTier,
                static_cast<int>(pool.size()), classThreshold);

    // Evita proponer tres clones casi idénticos (Arial/Swiss/Lucida...).
    QVector<InkShape> chosenShapes;
    const auto isDuplicate = [&](const Hit &hit) {
        for (const InkShape &chosen : chosenShapes) {
            if (compareShapes(hit.line, chosen) >= kDuplicateSimilarity)
                return true;
        }
        return false;
    };

    int returned = 0;
    for (int index = 0; index < pool.size(); ++index) {
        const Hit &hit = *pool.at(index);
        if (returned >= kMaxCandidates)
            break;
        // Los clones se omiten, salvo cuando omitirlos dejaría la lista por
        // debajo de cinco: ahí se prefiere repetir el estilo a recortar.
        const int remaining = pool.size() - index; // Incluye el actual.
        if (returned > 0 && returned + remaining > kMinimumCandidates && isDuplicate(hit))
            continue;
        chosenShapes.append(hit.line);

        FontCandidate candidate;
        candidate.family = tr("%1 — %2").arg(hit.family, hit.style);
        candidate.score = hit.score;
        candidate.reliable = hit.score >= kReliableScore;
        assignProvenance(&candidate, hit.family);
        if (!dumpDir.isEmpty()) {
            // Muestra legible de las elegidas para comparar el conjunto a ojo.
            renderCandidateWithGlyphs(hit.family, hit.style, text, 48, request.vertical).image
                .save(dumpDir + QStringLiteral("/top-%1.png")
                          .arg(returned + 1, 2, 10, QLatin1Char('0')));
        }
        response.candidates.append(candidate);
        ++returned;
    }

    response.ok = true;
    // Si el OCR partió palabras ("FI N ISH ED"), se repite la comparación con
    // el texto unido ("FINISHED") y se queda la mejor: la variante de espacios
    // solo llega a las primeras candidatas del texto partido y no encuentra la
    // fuente si esa lectura la dejó fuera de la cabeza.
    if (!request.vertical && !cjk && looksLikeSplitOcrText(text)) {
        FontMatchRequest joined = request;
        joined.text = text;
        joined.text.remove(QLatin1Char(' '));
        const FontMatchResponse joinedResponse = match(joined);
        const double ownScore = response.candidates.isEmpty()
                                    ? -1.0
                                    : response.candidates.first().score;
        if (joinedResponse.ok && !joinedResponse.candidates.isEmpty()
            && joinedResponse.candidates.first().score > ownScore)
            response = joinedResponse;
    }
    return response;
}

} // namespace et
