#pragma once

#include <QCache>
#include <QMutex>
#include <QObject>
#include <QStringList>

#include "DetEngine.h"
#include "RecEngine.h"
#include "core/PluginInterfaces.h"

namespace et {

/// OCR real: detecta cajas de texto con el modelo DB de PP-OCR y transcribe
/// cada una con el modelo de reconocimiento, ambos sobre ONNX Runtime.
///
/// Descarta, de forma conservadora, las cajas que el modelo deja vacías o con
/// confianza media baja: es preferible una región sin texto a una transcripción
/// inventada que el usuario deba borrar.
class OnnxOcrPlugin : public QObject, public IOcrProvider
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.editortrad.IOcrProvider/1" FILE "plugin.json")
    Q_INTERFACES(et::IOcrProvider)

public:
    OnnxOcrPlugin();

    QString id() const override { return QStringLiteral("onnx-ocr"); }
    QString displayName() const override { return tr("OCR PP-OCR (ONNX Runtime)"); }

    /// Idiomas que el usuario puede pedir. Se calcula al arrancar a partir de
    /// los modelos instalados: un idioma sin modelo no aparece, así el
    /// instalador puede copiar o no cada archivo sin tocar el motor.
    QStringList languages() const override { return m_languages; }

    OcrResponse detect(const OcrRequest &request) override;

private:
    /// Lectura de una línea: qué modelo la reconoció, a qué escala de entrada y
    /// el resultado. La escala se reutiliza al reconocer cada palabra.
    struct LineReading {
        Recognition recognition;
        int height = 48;
        RecEngine *engine = nullptr;
    };

    /// Reconoce con el modelo del idioma pedido. En texto no CJK usa el modelo
    /// latino y, si la línea no lleva acentos, el inglés (más preciso con
    /// apóstrofos y comillas); el latino conserva los acentos del español. Si la
    /// línea mezcla dígitos en texto alfabético, reintenta a otra escala y
    /// prefiere la lectura sin dígitos.
    LineReading readLine(const QImage &crop, const QString &language);

    /// Segunda lectura de una línea con poco contraste: binariza el recorte y
    /// lo prueba también invertido (texto claro sobre fondo oscuro). Solo se
    /// acepta cuando supera con claridad a la lectura directa.
    LineReading readEnhanced(const QImage &crop, const QString &language, const LineReading &direct);

    DetEngine m_detector;
    /// Modelo CJK de PP-OCRv5: chino, japonés e inglés, incluido el texto
    /// girado. Si no está, se usa el chino de PP-OCRv4 (sin kana).
    RecEngine m_recognizer;
    /// Segundo modelo de reconocimiento (PP-OCRv4 chino, `rec.onnx`), ya
    /// presente en models/. Se consulta como segunda opinión en líneas de
    /// caracteres chinos: es otra red entrenada con otros datos y acierta
    /// glifos que el modelo CJK principal confunde.
    RecEngine m_legacyRecognizer;
    bool m_hasLegacy = false;
    RecEngine m_latinRecognizer;   ///< PP-OCRv5 latino: acentos y alfabeto general.
    RecEngine m_englishRecognizer; ///< PP-OCRv5 inglés: apóstrofos y comillas.
    RecEngine m_koreanRecognizer;  ///< PP-OCRv5 coreano: hangul.
    RecEngine m_russianRecognizer; ///< PP-OCRv5 eslavo: ruso, ucraniano y bielorruso.

    QStringList m_languages;
    bool m_hasKorean = false;
    bool m_hasRussian = false;

    QCache<QString, OcrResponse> m_cache{8};
    mutable QMutex m_cacheMutex;
};

} // namespace et
