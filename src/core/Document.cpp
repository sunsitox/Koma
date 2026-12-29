#include "core/Document.h"

#include "core/ImageLoader.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace et {
namespace {

constexpr int kProjectVersion = 1;
constexpr char kProjectFormat[] = "editortrad-project";

/// Lleva una inclinación a [-90, 90]. Un giro de 180° es el mismo rectángulo.
double normalizedBlockAngle(double angle)
{
    angle = std::fmod(angle, 180.0);
    if (angle > 90.0)
        angle -= 180.0;
    if (angle <= -90.0)
        angle += 180.0;
    if (std::abs(angle) < 0.05)
        return 0.0;
    return angle;
}

/// Contorno de un bloque de varias líneas rectas: sigue cada renglón y solo
/// une con un puente estrecho el hueco entre dos líneas. Así el bloque no es
/// un rectángulo que ocupa las esquinas vacías de los renglones cortos. Si el
/// resultado no es un solo contorno (o llena el rectángulo entero), se queda
/// el rectángulo de siempre.
QPolygonF steppedGroupPolygon(const QVector<QRectF> &input, const QRectF &bounds)
{
    QVector<QRectF> lines;
    for (const QRectF &rect : input) {
        const QRectF normalized = rect.normalized();
        if (normalized.width() >= 2.0 && normalized.height() >= 2.0)
            lines.append(normalized);
    }
    if (lines.size() < 2)
        return rectToPolygon(bounds);
    std::sort(lines.begin(), lines.end(), [](const QRectF &a, const QRectF &b) {
        const double tolerance = std::min(a.height(), b.height()) * 0.5;
        if (std::abs(a.center().y() - b.center().y()) > tolerance)
            return a.center().y() < b.center().y();
        return a.left() < b.left();
    });
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    for (const QRectF &line : lines)
        path.addRect(line);
    for (int i = 1; i < lines.size(); ++i) {
        const QRectF &previous = lines.at(i - 1);
        const QRectF &current = lines.at(i);
        const double left = std::max(previous.left(), current.left());
        const double right = std::min(previous.right(), current.right());
        if (right - left < 2.0)
            continue;
        const double top = std::min(previous.bottom(), current.bottom());
        const double bottom = std::max(previous.top(), current.top());
        if (bottom <= top)
            continue;
        path.addRect(QRectF(QPointF(left, top), QPointF(right, bottom)));
    }
    path = path.simplified();
    const QList<QPolygonF> parts = path.toSubpathPolygons();
    if (parts.size() != 1)
        return rectToPolygon(bounds);
    QPolygonF polygon = parts.first();
    if (polygon.size() > 1 && polygon.first() == polygon.last())
        polygon.removeLast();
    if (polygon.size() < 3)
        return rectToPolygon(bounds);

    // Área del contorno (shoelace): si apenas ahorra espacio, el rectángulo
    // de siempre es más simple de editar.
    double twiceArea = 0.0;
    for (int i = 0; i < polygon.size(); ++i) {
        const QPointF &a = polygon.at(i);
        const QPointF &b = polygon.at((i + 1) % polygon.size());
        twiceArea += a.x() * b.y() - b.x() * a.y();
    }
    const double area = std::abs(twiceArea) / 2.0;
    const QRectF box = bounds.normalized();
    if (box.width() * box.height() <= 0.0
        || area >= box.width() * box.height() * 0.985)
        return rectToPolygon(box);
    return polygon;
}

} // namespace

bool Document::loadImage(const QString &path, QString *error)
{
    const QImage image = loadImageFile(path);
    if (image.isNull()) {
        if (error)
            *error = QObject::tr("No se pudo abrir la imagen: %1").arg(path);
        return false;
    }

    clear();
    m_image = image;
    m_imageSize = image.size();
    m_imagePath = QFileInfo(path).absoluteFilePath();
    recomputeFingerprint();
    return true;
}

void Document::clear()
{
    m_image = QImage();
    m_imageSize = QSize();
    m_imagePath.clear();
    m_fingerprint.clear();
    m_projectPath.clear();
    m_blocks.clear();
    m_idCounter = 0;
    m_dirty = false;
}

void Document::recomputeFingerprint()
{
    m_fingerprint.clear();
    QFile file(m_imagePath);
    if (!file.open(QIODevice::ReadOnly))
        return;
    QCryptographicHash hash(QCryptographicHash::Sha1);
    if (hash.addData(&file))
        m_fingerprint = QString::fromLatin1(hash.result().toHex());
}

void Document::setSourceLanguage(const QString &language)
{
    if (m_sourceLanguage == language)
        return;
    m_sourceLanguage = language;
    m_dirty = true;
}

void Document::setTargetLanguage(const QString &language)
{
    if (m_targetLanguage == language)
        return;
    m_targetLanguage = language;
    m_dirty = true;
}

TextBlock *Document::blockAt(int index)
{
    if (index < 0 || index >= m_blocks.size())
        return nullptr;
    return &m_blocks[index];
}

const TextBlock *Document::blockAt(int index) const
{
    if (index < 0 || index >= m_blocks.size())
        return nullptr;
    return &m_blocks.at(index);
}

int Document::indexOfBlockId(const QString &id) const
{
    for (int i = 0; i < m_blocks.size(); ++i) {
        if (m_blocks.at(i).id == id)
            return i;
    }
    return -1;
}

QString Document::newBlockId()
{
    ++m_idCounter;
    return QStringLiteral("b%1").arg(m_idCounter, 3, 10, QLatin1Char('0'));
}

int Document::addBlock(const QRectF &rect)
{
    TextBlock block;
    block.id = newBlockId();
    block.rect = rect.normalized();
    block.polygon = rectToPolygon(block.rect);
    block.geometryEdited = true;
    m_blocks.append(block);
    m_dirty = true;
    return m_blocks.size() - 1;
}

void Document::removeBlock(int index)
{
    if (index < 0 || index >= m_blocks.size())
        return;
    m_blocks.remove(index);
    m_dirty = true;
}

void Document::setBlockRect(int index, const QRectF &rect, bool userEdited)
{
    TextBlock *block = blockAt(index);
    if (!block)
        return;
    const QRectF previous = block->rect;
    block->rect = rect.normalized();
    if (block->polygon.isEmpty()) {
        block->polygon = rectToPolygon(block->rect);
    } else if (qFuzzyCompare(previous.width(), block->rect.width())
               && qFuzzyCompare(previous.height(), block->rect.height())) {
        // Solo se movió: el polígono girado acompaña al bloque. Sin esto la
        // caja se quedaba en su sitio y solo se movía el número.
        block->polygon.translate(block->rect.topLeft() - previous.topLeft());
    } else {
        // Cambió el tamaño: si el bloque estaba ladeado, el cuadrilátero
        // conserva su inclinación y se ajusta a la nueva caja envolvente. Si
        // está recto, vuelve al rectángulo cerrado de siempre.
        const OrientedBox frame = orientedBox(previous, block->polygon);
        const double angle = normalizedBlockAngle(frame.angle);
        if (angle == 0.0 || !frame.isValid()) {
            block->polygon = rectToPolygon(block->rect);
        } else {
            const double radians = angle * M_PI / 180.0;
            const double c = std::abs(std::cos(radians));
            const double s = std::abs(std::sin(radians));
            const double det = c * c - s * s;
            const double boxWidth = block->rect.width();
            const double boxHeight = block->rect.height();
            double width = 0.0;
            double height = 0.0;
            if (det > 0.05) {
                width = (boxWidth * c - boxHeight * s) / det;
                height = (boxHeight * c - boxWidth * s) / det;
            }
            if (det <= 0.05 || width < 1.0 || height < 1.0) {
                // Cerca de 45° la caja no determina los dos lados por separado:
                // se conserva la proporción original escalando el área.
                const double scale = std::sqrt((boxWidth * boxHeight)
                                               / std::max(1.0, frame.width * frame.height));
                width = frame.width * scale;
                height = frame.height * scale;
            }
            block->polygon = orientedQuad(block->rect.center(), width, height, angle);
        }
    }
    if (userEdited)
        block->geometryEdited = true;
    ++block->revision;
    m_dirty = true;
}

void Document::setBlockFrame(int index, const QPointF &center, double width, double height,
                             double angleDegrees, bool userEdited)
{
    TextBlock *block = blockAt(index);
    if (!block)
        return;
    width = std::max(1.0, width);
    height = std::max(1.0, height);
    const double angle = normalizedBlockAngle(angleDegrees);
    if (angle == 0.0) {
        const QRectF rect(QPointF(center.x() - width / 2.0, center.y() - height / 2.0),
                          QSizeF(width, height));
        block->rect = rect.normalized();
        block->polygon = rectToPolygon(block->rect);
    } else {
        const QPolygonF quad = orientedQuad(center, width, height, angle);
        block->polygon = quad;
        block->rect = quad.boundingRect().normalized();
    }
    if (userEdited)
        block->geometryEdited = true;
    ++block->revision;
    m_dirty = true;
}

void Document::setBlockAngle(int index, double angleDegrees, bool userEdited)
{
    const TextBlock *block = blockAt(index);
    if (!block)
        return;
    const OrientedBox frame = orientedBox(block->rect, block->polygon);
    if (!frame.isValid()) {
        setBlockFrame(index, block->rect.center(), block->rect.width(), block->rect.height(),
                      angleDegrees, userEdited);
        return;
    }
    setBlockFrame(index, frame.center, frame.width, frame.height, angleDegrees, userEdited);
}

void Document::setBlockPolygon(int index, const QPolygonF &polygon, bool userEdited)
{
    TextBlock *block = blockAt(index);
    if (!block || polygon.size() < 3)
        return;
    block->polygon = polygon;
    block->rect = polygon.boundingRect().normalized();
    if (userEdited)
        block->geometryEdited = true;
    ++block->revision;
    m_dirty = true;
}

void Document::setBlockText(int index, const QString &text, bool userEdited)
{
    TextBlock *block = blockAt(index);
    if (!block)
        return;
    if (block->text == text)
        return;
    block->text = text;
    if (userEdited)
        block->textEdited = true;
    // La traducción vigente deja de corresponder al texto transcrito. Si el
    // usuario la había escrito, se conserva pero el bloque vuelve a pendiente.
    if (!block->translationEdited) {
        block->translation.clear();
        block->suggestedTranslation.clear();
    }
    block->status = BlockStatus::Pending;
    ++block->revision;
    m_dirty = true;
}

void Document::setBlockTranslation(int index, const QString &text, bool userEdited)
{
    TextBlock *block = blockAt(index);
    if (!block)
        return;
    if (block->translation == text)
        return;
    block->translation = text;
    if (userEdited)
        block->translationEdited = true;
    ++block->revision;
    m_dirty = true;
}

void Document::setBlockStatus(int index, BlockStatus status)
{
    TextBlock *block = blockAt(index);
    if (!block || block->status == status)
        return;
    block->status = status;
    m_dirty = true;
}

void Document::setBlockScene(int index, int scene)
{
    TextBlock *block = blockAt(index);
    if (!block)
        return;
    scene = std::max(1, scene);
    if (block->scene == scene)
        return;
    block->scene = scene;
    m_dirty = true;
}

void Document::setBlockFonts(int index, const QVector<FontCandidate> &candidates)
{
    TextBlock *block = blockAt(index);
    if (!block)
        return;
    block->fonts = candidates;
    m_dirty = true;
}

int Document::applyDetectedRegions(const QVector<DetectedRegion> &regions, const QString &engine)
{
    int added = 0;

    for (const DetectedRegion &region : regions) {
        const QRectF rect = region.rect.normalized();
        if (rect.width() < 1.0 || rect.height() < 1.0)
            continue;

        // Una región manual puede contener varias líneas pequeñas: su IoU
        // con cada línea es bajo aunque el texto ya pertenezca al bloque.
        // Conserva el bloque completo; «Leer» permite actualizarlo a petición.
        const double regionArea = rect.width() * rect.height();
        const bool coveredByManualBlock = std::any_of(
            m_blocks.cbegin(), m_blocks.cend(), [&](const TextBlock &block) {
                if (!block.geometryEdited)
                    return false;
                const QRectF intersection = block.rect.intersected(rect);
                return intersection.width() * intersection.height() >= regionArea * 0.8;
            });
        if (coveredByManualBlock)
            continue;

        int bestIndex = -1;
        double bestOverlap = 0.0;
        for (int i = 0; i < m_blocks.size(); ++i) {
            const double overlap = intersectionOverUnion(m_blocks.at(i).rect, rect);
            if (overlap > bestOverlap) {
                bestOverlap = overlap;
                bestIndex = i;
            }
        }

        if (bestIndex >= 0 && bestOverlap >= 0.5) {
            TextBlock &block = m_blocks[bestIndex];
            if (!block.geometryEdited) {
                block.rect = rect;
                block.polygon = region.polygon.isEmpty() ? rectToPolygon(rect) : region.polygon;
                block.vertical = region.vertical;
            }
            const bool textChanged = !block.textEdited && block.text != region.text;
            if (!block.textEdited)
                block.alternatives = region.alternatives;
            if (textChanged) {
                block.ocrText = region.text;
                block.text = region.text;
                block.confidence = region.confidence;
            }
            if (!engine.isEmpty())
                block.engine = engine;
            if (textChanged && !block.translationEdited) {
                block.translation.clear();
                block.suggestedTranslation.clear();
                block.status = BlockStatus::Pending;
                ++block.revision;
            }
            continue;
        }

        TextBlock block;
        block.id = newBlockId();
        block.rect = rect;
        block.polygon = region.polygon.isEmpty() ? rectToPolygon(rect) : region.polygon;
        block.ocrText = region.text;
        block.alternatives = region.alternatives;
        block.text = region.text;
        block.confidence = region.confidence;
        block.vertical = region.vertical;
        block.engine = engine;
        m_blocks.append(block);
        ++added;
    }

    if (added > 0 || !regions.isEmpty())
        m_dirty = true;
    return added;
}

bool Document::moveBlock(int from, int to)
{
    if (from < 0 || from >= m_blocks.size() || to < 0 || to >= m_blocks.size() || from == to)
        return false;
    m_blocks.move(from, to);
    m_dirty = true;
    return true;
}

TranslationApplyResult Document::applyTranslations(const QHash<QString, QString> &translations,
                                                   const QHash<QString, QString> &requestedTexts,
                                                   bool force)
{
    TranslationApplyResult result;
    for (TextBlock &block : m_blocks) {
        const auto it = translations.constFind(block.id);
        if (it == translations.constEnd())
            continue;
        const QString value = it.value();
        if (value.trimmed().isEmpty())
            continue;

        // La solicitud salió con un texto que ya no es el vigente: aplicar esta
        // respuesta escribiría la traducción de una frase que el usuario cambió.
        const auto requested = requestedTexts.constFind(block.id);
        if (requested != requestedTexts.constEnd()
            && requested.value().trimmed() != block.text.trimmed()) {
            ++result.outdated;
            continue;
        }

        block.suggestedTranslation = value;
        if (block.translationEdited && !force) {
            ++result.keptEdited;
            continue;
        }
        block.translation = value;
        block.translationEdited = false;
        block.status = BlockStatus::Pending;
        ++block.revision;
        ++result.applied;
    }
    if (result.applied > 0)
        m_dirty = true;
    return result;
}

QVector<QPair<QString, QString>> Document::translationItems() const
{
    QVector<QPair<QString, QString>> items;
    for (const TextBlock &block : m_blocks) {
        if (block.status == BlockStatus::Skipped)
            continue;
        const QString text = block.text.trimmed();
        if (text.isEmpty())
            continue;
        items.append({block.id, text});
    }
    return items;
}

QString Document::contextSummary() const
{
    QStringList parts;
    for (const TextBlock &block : m_blocks) {
        if (block.status == BlockStatus::Skipped)
            continue;
        const QString text = block.text.trimmed();
        if (!text.isEmpty())
            parts.append(text);
        if (parts.size() >= 40)
            break;
    }
    return parts.join(QStringLiteral(" | "));
}

QVector<int> Document::sceneNumbers() const
{
    QVector<int> scenes;
    for (const TextBlock &block : m_blocks) {
        const int scene = std::max(1, block.scene);
        if (!scenes.contains(scene))
            scenes.append(scene);
    }
    return scenes;
}

int Document::maxScene() const
{
    int maximum = 1;
    for (const TextBlock &block : m_blocks)
        maximum = std::max(maximum, std::max(1, block.scene));
    return maximum;
}

QVector<QPair<QString, QString>> Document::translationItemsForScene(int scene) const
{
    QVector<QPair<QString, QString>> items;
    for (const TextBlock &block : m_blocks) {
        if (std::max(1, block.scene) != scene || block.status == BlockStatus::Skipped)
            continue;
        const QString text = block.text.trimmed();
        if (text.isEmpty())
            continue;
        items.append({block.id, text});
    }
    return items;
}

QStringList Document::sceneContextBefore(int scene, const QString &blockId) const
{
    QStringList lines;
    for (const TextBlock &block : m_blocks) {
        if (block.id == blockId)
            break;
        if (std::max(1, block.scene) != scene || block.status == BlockStatus::Skipped)
            continue;
        const QString text = block.text.trimmed();
        if (!text.isEmpty())
            lines.append(text);
    }
    return lines;
}

QVector<DetectedRegion> groupLinesIntoBlocks(const QVector<DetectedRegion> &regions)
{
    if (regions.size() < 2)
        return regions;

    QVector<int> parent(regions.size());
    for (int i = 0; i < parent.size(); ++i)
        parent[i] = i;

    // Raíz del grupo, con compresión de camino.
    auto find = [&parent](int index) {
        while (parent.at(index) != index) {
            parent[index] = parent.at(parent.at(index));
            index = parent.at(index);
        }
        return index;
    };

    // Marco orientado de cada línea: en texto ladeado la caja recta no dice
    // dónde está la línea de verdad (es alta y pisa a las vecinas). El grupo
    // y el corte de párrafo se miden en los ejes de la línea.
    struct RegionFrame {
        QPointF center;
        double width = 0.0;
        double height = 0.0;
        double angle = 0.0;
    };
    QVector<RegionFrame> frames(regions.size());
    for (int i = 0; i < regions.size(); ++i) {
        const DetectedRegion &region = regions.at(i);
        const QRectF rect = region.rect.normalized();
        const OrientedBox box = orientedBox(rect, region.polygon);
        RegionFrame &frame = frames[i];
        frame.center = box.isValid() ? box.center : rect.center();
        frame.width = box.isValid() ? box.width : rect.width();
        frame.height = box.isValid() ? box.height : rect.height();
        frame.angle = box.isValid() ? box.angle : 0.0;
    }

    for (int i = 0; i < regions.size(); ++i) {
        const DetectedRegion &a = regions.at(i);
        const QRectF ra = a.rect.normalized();
        if (a.vertical || a.text.trimmed().isEmpty() || ra.width() < 2.0 || ra.height() < 2.0)
            continue;
        const RegionFrame &fa = frames.at(i);
        if (fa.width < 2.0 || fa.height < 2.0)
            continue;
        for (int j = i + 1; j < regions.size(); ++j) {
            const DetectedRegion &b = regions.at(j);
            if (b.vertical || b.text.trimmed().isEmpty())
                continue;
            const RegionFrame &fb = frames.at(j);
            if (fb.width < 2.0 || fb.height < 2.0)
                continue;
            // Misma orientación: dos líneas con inclinaciones distintas no son
            // el mismo párrafo.
            if (std::abs(fa.angle - fb.angle) > 8.0)
                continue;
            // Altura de letra parecida: un título sobre una nota no es el mismo
            // globo, aunque esté cerca. La caja del detector varía con los
            // acentos y las mayúsculas, así que se tolera hasta la mitad.
            const double minHeight = std::min(fa.height, fb.height);
            const double maxHeight = std::max(fa.height, fb.height);
            if (minHeight / maxHeight < 0.5)
                continue;
            // Posición de B en los ejes de A: cuánto baja y cuánto se desplaza
            // a lo largo de la línea.
            const double radians = fa.angle * M_PI / 180.0;
            const double c = std::cos(radians);
            const double s = std::sin(radians);
            const QPointF delta = fb.center - fa.center;
            const double along = delta.x() * c + delta.y() * s;
            const double across = -delta.x() * s + delta.y() * c;
            const double gap = std::abs(across) - (fa.height + fb.height) / 2.0;
            // El hueco de un párrafo es corto; entre párrafos hay una línea en
            // blanco, mayor que la altura de letra. Antes se unían todos los
            // renglones de la página en un solo bloque.
            const double meanHeight = (fa.height + fb.height) / 2.0;
            if (gap > meanHeight * 1.8)
                continue;
            if (gap > meanHeight * 0.85) {
                // Párrafo alineado a la izquierda (carta, prosa): tras el
                // blanco el renglón siguiente vuelve al mismo margen. Un globo
                // centrado no comparte margen izquierdo y sus líneas siguen
                // juntas aunque el interlineado sea holgado.
                const bool centered = std::abs(along) <= meanHeight * 0.35;
                const double leftDelta =
                    std::abs(-along - (fa.width - fb.width) / 2.0);
                if (!centered && leftDelta <= meanHeight * 0.8)
                    continue;
            }
            // Alineadas: dos globos en columnas distintas no se unen.
            const double overlap = (fa.width + fb.width) / 2.0 - std::abs(along);
            if (overlap < std::min(fa.width, fb.width) * 0.3)
                continue;

            const int rootA = find(i);
            const int rootB = find(j);
            if (rootA != rootB)
                parent[rootB] = rootA;
        }
    }

    // Un polígono cerrado de rectángulo (cinco puntos) da 0°; un cuadrilátero
    // ladeado devuelve la inclinación de su lado superior.
    auto polygonTilt = [](const QPolygonF &polygon) {
        return polygonAngleDegrees(polygon);
    };

    struct Group {
        DetectedRegion region;
        QVector<QRectF> rects;      // rectángulos de cada línea, para el polígono
        QVector<QPolygonF> polygons; // polígonos de cada línea, para el girado
        QStringList lines;          // texto limpio de cada línea
        QVector<QStringList> options; // alternativas de cada línea
        double tilt = 0.0;
    };
    QHash<int, int> slotOfRoot;
    QVector<Group> groups;
    for (int i = 0; i < regions.size(); ++i) {
        const int root = find(i);
        const auto slot = slotOfRoot.constFind(root);
        const DetectedRegion &line = regions.at(i);
        if (slot == slotOfRoot.constEnd()) {
            slotOfRoot.insert(root, groups.size());
            Group group;
            group.region = line;
            group.rects.append(line.rect.normalized());
            group.polygons.append(line.polygon.size() >= 4
                                     ? line.polygon
                                     : rectToPolygon(line.rect.normalized()));
            group.lines.append(line.text.trimmed());
            group.options.append(line.alternatives);
            group.tilt = polygonTilt(line.polygon);
            groups.append(group);
            continue;
        }
        Group &group = groups[slot.value()];
        group.region.rect = group.region.rect.normalized().united(line.rect.normalized());
        group.rects.append(line.rect.normalized());
        group.polygons.append(line.polygon.size() >= 4
                                 ? line.polygon
                                 : rectToPolygon(line.rect.normalized()));
        // Si las líneas no comparten inclinación, el bloque queda recto.
        if (std::abs(polygonTilt(line.polygon) - group.tilt) > 10.0)
            group.tilt = 0.0;
        const QString current = group.region.text.trimmed();
        const QString next = line.text.trimmed();
        group.lines.append(next);
        group.options.append(line.alternatives);
        group.region.text = current.isEmpty()
                                ? next
                                : (next.isEmpty()
                                       ? current
                                       : current + QLatin1Char(' ') + next);
        // La confianza del bloque es la de su línea más floja.
        if (line.confidence >= 0.0)
            group.region.confidence = group.region.confidence < 0.0
                                          ? line.confidence
                                          : std::min(group.region.confidence, line.confidence);
    }

    // Otras lecturas del bloque: cada línea trae las suyas; se cambia una
    // línea y se conservan las demás, igual que al releer una región.
    for (Group &group : groups) {
        int wanted = 0;
        for (const QStringList &options : group.options)
            wanted = std::max(wanted, int(options.size()));
        QStringList alternatives;
        const QString text = group.region.text.trimmed();
        for (int part = 0; part < group.lines.size() && alternatives.size() < wanted; ++part) {
            for (const QString &option : group.options.at(part)) {
                if (alternatives.size() >= wanted)
                    break;
                QStringList combined = group.lines;
                combined[part] = option.trimmed();
                const QString joined = combined.join(QLatin1Char(' '));
                if (joined.isEmpty() || joined == text || alternatives.contains(joined))
                    continue;
                alternatives.append(joined);
            }
        }
        group.region.alternatives = alternatives;
    }

    // Polígono de cada bloque. Si sus líneas están ladeadas, el bloque se mide
    // en el eje de la línea y se devuelve girado: una caja recta no sigue al
    // rótulo y deja esquinas fuera.
    QVector<DetectedRegion> grouped;
    grouped.reserve(groups.size());
    for (Group &group : groups) {
        if (std::abs(group.tilt) >= 1.0 && group.rects.size() >= 2) {
            // Para enderezar una línea que sube hacia la derecha (ángulo
            // negativo) hay que girar en sentido horario: -group.tilt.
            QTransform toFrame;
            toFrame.rotate(-group.tilt);
            QRectF frameBox;
            for (const QPolygonF &line : group.polygons) {
                if (line.size() < 4)
                    continue;
                frameBox = frameBox.united(toFrame.map(line).boundingRect());
            }
            QTransform back;
            back.rotate(group.tilt);
            QPolygonF quad;
            quad << back.map(frameBox.topLeft()) << back.map(frameBox.topRight())
                 << back.map(frameBox.bottomRight()) << back.map(frameBox.bottomLeft());
            group.region.rect = quad.boundingRect();
            group.region.polygon = quad;
        } else if (std::abs(group.tilt) >= 1.0 && group.rects.size() == 1
                   && group.region.polygon.size() >= 4) {
            // Una sola línea ladeada conserva el polígono que trajo el OCR.
        } else if (group.rects.size() >= 2) {
            group.region.polygon = steppedGroupPolygon(group.rects, group.region.rect);
        } else {
            group.region.polygon = rectToPolygon(group.region.rect);
        }
        grouped.append(group.region);
    }
    return grouped;
}

void Document::sortBlocksInReadingOrder()
{
    if (m_blocks.size() < 2)
        return;

    bool allVertical = true;
    for (const TextBlock &block : m_blocks) {
        if (!block.vertical) {
            allVertical = false;
            break;
        }
    }
    if (allVertical) {
        // Página de columnas: cada columna se lee de arriba abajo y las
        // columnas de derecha a izquierda. Con el reparto por filas de abajo,
        // una columna larga se colaba antes que la de su derecha.
        QHash<QString, QRectF> rects;
        QVector<QString> ids;
        for (const TextBlock &block : m_blocks) {
            rects.insert(block.id, block.rect);
            ids.append(block.id);
        }
        std::stable_sort(ids.begin(), ids.end(), [&rects](const QString &a, const QString &b) {
            return rects.value(a).left() > rects.value(b).left();
        });
        QVector<QRectF> columns;
        QHash<QString, int> rank;
        for (const QString &id : ids) {
            const QRectF rect = rects.value(id);
            int column = -1;
            for (int i = 0; i < columns.size(); ++i) {
                const QRectF &span = columns.at(i);
                const double shared = std::min(span.right(), rect.right())
                                      - std::max(span.left(), rect.left());
                if (shared > 0.5 * std::min(span.width(), rect.width())) {
                    column = i;
                    break;
                }
            }
            if (column < 0) {
                columns.append(rect);
                column = columns.size() - 1;
            } else {
                columns[column] = columns.at(column).united(rect);
            }
            rank.insert(id, column);
        }
        std::stable_sort(m_blocks.begin(), m_blocks.end(),
                         [&rank](const TextBlock &a, const TextBlock &b) {
                             const int rankA = rank.value(a.id, 0);
                             const int rankB = rank.value(b.id, 0);
                             if (rankA != rankB)
                                 return rankA < rankB;
                             return a.rect.top() < b.rect.top();
                         });
        m_dirty = true;
        return;
    }

    double totalHeight = 0.0;
    for (const TextBlock &block : m_blocks)
        totalHeight += block.rect.height();
    const double band = std::max(8.0, (totalHeight / m_blocks.size()) * 0.6);

    std::stable_sort(m_blocks.begin(), m_blocks.end(), [band](const TextBlock &a, const TextBlock &b) {
        const int rowA = static_cast<int>(std::floor(a.rect.center().y() / band));
        const int rowB = static_cast<int>(std::floor(b.rect.center().y() / band));
        if (rowA != rowB)
            return rowA < rowB;
        // Texto vertical: la misma columna se lee de arriba abajo y las
        // columnas de derecha a izquierda. Sin separar los dos casos, una
        // columna baja se colaba antes que la de su derecha.
        if (a.vertical && b.vertical) {
            const double sharedX = std::min(a.rect.right(), b.rect.right())
                                   - std::max(a.rect.left(), b.rect.left());
            if (sharedX > 0.5 * std::min(a.rect.width(), b.rect.width()))
                return a.rect.top() < b.rect.top();
            return a.rect.right() > b.rect.right();
        }
        return a.rect.left() < b.rect.left();
    });
    m_dirty = true;
}

QString Document::imageFileName() const
{
    if (m_imagePath.isEmpty())
        return {};
    return QFileInfo(m_imagePath).fileName();
}

QByteArray Document::toJson() const
{
    QJsonObject root;
    root.insert(QStringLiteral("format"), QString::fromLatin1(kProjectFormat));
    root.insert(QStringLiteral("version"), kProjectVersion);

    QJsonObject image;
    image.insert(QStringLiteral("path"), m_imagePath);
    // Referencia relativa al proyecto: permite mover la carpeta completa y
    // reabrir el trabajo aunque cambie la ruta absoluta.
    QString relativePath;
    if (!m_projectPath.isEmpty() && !m_imagePath.isEmpty()) {
        relativePath = QDir(QFileInfo(m_projectPath).absolutePath())
                           .relativeFilePath(m_imagePath);
    }
    image.insert(QStringLiteral("relativePath"), relativePath);
    image.insert(QStringLiteral("fileName"), imageFileName());
    image.insert(QStringLiteral("width"), m_imageSize.width());
    image.insert(QStringLiteral("height"), m_imageSize.height());
    image.insert(QStringLiteral("sha1"), m_fingerprint);
    root.insert(QStringLiteral("image"), image);

    QJsonObject languages;
    languages.insert(QStringLiteral("source"), m_sourceLanguage);
    languages.insert(QStringLiteral("target"), m_targetLanguage);
    root.insert(QStringLiteral("languages"), languages);

    QJsonArray blocksArray;
    for (const TextBlock &block : m_blocks)
        blocksArray.append(block.toJson());
    root.insert(QStringLiteral("blocks"), blocksArray);

    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool Document::fromJson(const QByteArray &json, QString *error)
{
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (document.isNull() || !document.isObject()) {
        if (error)
            *error = QObject::tr("El proyecto no es un JSON válido: %1").arg(parseError.errorString());
        return false;
    }

    const QJsonObject root = document.object();
    if (root.value(QStringLiteral("format")).toString() != QLatin1String(kProjectFormat)) {
        if (error)
            *error = QObject::tr("El archivo no es un proyecto de Koma.");
        return false;
    }

    const QJsonObject image = root.value(QStringLiteral("image")).toObject();
    const QString storedPath = image.value(QStringLiteral("path")).toString();
    const QString fileName = image.value(QStringLiteral("fileName")).toString();
    const QString expectedFingerprint = image.value(QStringLiteral("sha1")).toString();

    const QString relativePath = image.value(QStringLiteral("relativePath")).toString();
    QString resolvedPath;
    if (!relativePath.isEmpty() && !m_projectPath.isEmpty()) {
        const QString candidate = QFileInfo(m_projectPath).absoluteDir().filePath(relativePath);
        if (QFileInfo::exists(candidate))
            resolvedPath = candidate;
    }
    if (resolvedPath.isEmpty())
        resolvedPath = storedPath;
    if (!QFileInfo::exists(resolvedPath) && !m_projectPath.isEmpty()) {
        const QString sibling = QFileInfo(m_projectPath).absoluteDir().filePath(fileName);
        if (QFileInfo::exists(sibling))
            resolvedPath = sibling;
    }
    if (resolvedPath.isEmpty() || !QFileInfo::exists(resolvedPath)) {
        if (error) {
            *error = QObject::tr("No se encuentra la imagen del proyecto:\n%1").arg(storedPath);
        }
        return false;
    }

    QImage imageData(resolvedPath);
    if (imageData.isNull()) {
        if (error)
            *error = QObject::tr("No se pudo abrir la imagen: %1").arg(resolvedPath);
        return false;
    }

    if (!expectedFingerprint.isEmpty()) {
        const QString actualPath = QFileInfo(resolvedPath).absoluteFilePath();
        const QString previousPath = m_imagePath;
        m_imagePath = actualPath;
        recomputeFingerprint();
        const QString actualFingerprint = m_fingerprint;
        m_imagePath = previousPath;
        if (actualFingerprint != expectedFingerprint) {
            if (error) {
                *error = QObject::tr("La imagen cambió desde que se guardó el proyecto "
                                     "(huella distinta). Las coordenadas podrían no corresponder.");
            }
            return false;
        }
    }

    m_image = imageData;
    m_imageSize = imageData.size();
    m_imagePath = QFileInfo(resolvedPath).absoluteFilePath();
    recomputeFingerprint();
    m_blocks.clear();

    const QJsonObject languages = root.value(QStringLiteral("languages")).toObject();
    m_sourceLanguage = languages.value(QStringLiteral("source")).toString(QStringLiteral("auto"));
    m_targetLanguage = languages.value(QStringLiteral("target")).toString(QStringLiteral("es"));

    const QJsonArray blocksArray = root.value(QStringLiteral("blocks")).toArray();
    for (const QJsonValue &value : blocksArray) {
        const TextBlock block = TextBlock::fromJson(value.toObject());
        if (block.id.isEmpty())
            continue;
        m_blocks.append(block);
    }

    quint64 maxId = 0;
    for (const TextBlock &block : m_blocks) {
        if (!block.id.startsWith(QLatin1Char('b')))
            continue;
        bool ok = false;
        const quint64 number = block.id.mid(1).toULongLong(&ok);
        if (ok)
            maxId = std::max(maxId, number);
    }
    m_idCounter = maxId;
    m_dirty = false;
    return true;
}

bool Document::openProject(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QObject::tr("No se pudo leer el proyecto: %1").arg(path);
        return false;
    }
    m_projectPath = QFileInfo(path).absoluteFilePath();
    const QByteArray data = file.readAll();
    file.close();
    if (!fromJson(data, error))
        return false;
    m_projectPath = QFileInfo(path).absoluteFilePath();
    return true;
}

bool Document::saveProject(const QString &path, QString *error)
{
    if (!hasImage()) {
        if (error)
            *error = QObject::tr("No hay ninguna imagen abierta.");
        return false;
    }
    const QString absolutePath = QFileInfo(path).absoluteFilePath();
    QFile file(absolutePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = QObject::tr("No se pudo escribir el proyecto: %1").arg(path);
        return false;
    }
    // La ruta se fija antes de serializar para poder guardar la referencia
    // relativa a la imagen junto a la absoluta.
    m_projectPath = absolutePath;
    file.write(toJson());
    file.close();
    markClean();
    return true;
}

} // namespace et
