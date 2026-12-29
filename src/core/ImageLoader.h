#pragma once

#include "core/Types.h"

#include <QImage>
#include <QString>
#include <QTransform>

namespace et {

/// Carga una imagen desde disco.
///
/// Primero usa los decodificadores de Qt (PNG, JPG, BMP, GIF). Si Qt no puede
/// abrirla, en Windows se prueba el decodificador del sistema (WIC), que añade
/// formatos como WebP cuando el equipo lo tiene instalado.
QImage loadImageFile(const QString &path);

/// Recorta la zona de un bloque siguiendo su polígono. Si está ladeado, la
/// imagen resultante queda enderezada (texto horizontal) y rellena las esquinas
/// con el color de fondo estimado del borde. El margen se mide en píxeles.
QImage cropBlockRegion(const QImage &source, const QRectF &rect, const QPolygonF &polygon,
                       int padding = 0);

/// Transformación inversa del recorte enderezado: pasa coordenadas del
/// recorte devuelto por cropBlockRegion a coordenadas de la imagen original.
QTransform deskewedToImageTransform(const QImage &deskewed, const OrientedBox &box);

/// Mejora una imagen recortada antes de enviarla al OCR: denoise suave,
/// auto-contraste, corrección de gamma, ampliación 2× en regiones pequeñas y
/// nitidez. Si `enabled` es false, devuelve la imagen original sin cambios.
/// No toca el preproceso del plugin.
QImage enhanceForOcr(const QImage &source, bool enabled = true);

} // namespace et
