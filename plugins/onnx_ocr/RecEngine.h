#pragma once

#include <QImage>
#include <QString>
#include <QStringList>
#include <QVector>
#include <mutex>
#include <vector>

#include "OnnxRuntime.h"

namespace et {

/// Reescala una imagen con filtro Lanczos de 3 lóbulos. Se usa para preparar
/// el recorte de columnas estrechas antes de pasarlo al modelo.
QImage lanczosResample(const QImage &source, int width, int height);

struct Recognition {
    bool ok = false;
    QString text;
    /// Media de la probabilidad de los caracteres aceptados.
    double confidence = 0.0;
    /// La más baja de esas probabilidades. Una media alta puede tapar un solo
    /// carácter dudoso (一 y よ, ？ y ：), y ese carácter es el que hay que
    /// vigilar al comparar dos lecturas del mismo recorte.
    double minimumConfidence = 0.0;
    /// Una probabilidad por carácter de `text`, en el mismo orden. Sirve para
    /// saber si el signo dudoso de una línea es el de la pausa.
    QVector<double> charConfidences;
    QString error;
};

/// Reconocimiento de líneas con el modelo PP-OCR (CTC).
class RecEngine
{
public:
    RecEngine() = default;
    ~RecEngine() = default;

    RecEngine(const RecEngine &) = delete;
    RecEngine &operator=(const RecEngine &) = delete;

    void setPaths(const QString &runtimeDll, const QString &modelPath, const QString &dictPath);

    bool ensureLoaded(QString *error);

    /// `inputHeight` permite probar otra escala de entrada (el modelo admite
    /// altura dinámica): 48 es la de entrenamiento y 72 ayuda con tipografías
    /// donde una letra se confunde con un dígito.
    Recognition recognize(const QImage &lineCrop, int inputHeight = 48);

    /// Igual que `recognize`, pero reescala con un filtro Lanczos en vez del
    /// suavizado de Qt. Conserva los bordes de los trazos finos y recupera
    /// glifos pequeños (っ, ゃ, ー, ポ) en columnas estrechas.
    Recognition recognizeLanczos(const QImage &lineCrop, int inputHeight = 48);

    /// Hasta `count` lecturas distintas de la misma línea, de mejor a peor.
    /// La primera es la de `recognize` (voraz); las demás salen de una
    /// búsqueda por haces sobre la salida CTC del modelo. Cuesta una pasada
    /// más de reconocimiento, así que solo se llama cuando se piden opciones.
    QVector<Recognition> recognizeAlternatives(const QImage &lineCrop, int inputHeight = 48,
                                               int count = 1);

    QString dictionarySizeLabel() const;

private:
    /// Prepara el recorte e infiere: deja la salida CTC y su forma.
    bool runModel(const QImage &lineCrop, int inputHeight, std::vector<float> *output,
                  std::vector<int64_t> *outputShape, QString *error, bool lanczos = false);
    Recognition recognizeImpl(const QImage &lineCrop, int inputHeight, bool lanczos);

    OnnxRunner m_session;
    QStringList m_dictionary;
    QString m_runtimePath;
    QString m_modelPath;
    QString m_dictPath;
    QString m_error;
    std::mutex m_mutex;
};

} // namespace et
