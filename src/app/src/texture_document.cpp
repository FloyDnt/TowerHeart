#include "texture_document.hpp"

#include "app_context.hpp"
#include "template_drag.hpp"
#include "texture_replace.hpp"
#include "texture_replace_dialog.hpp"
#include "texture_view.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/picture_edit.hpp>

#include <QAbstractButton>
#include <QButtonGroup>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <utility>

namespace th::app {
namespace {

/// Width of the fact column; the canvas takes the rest.
constexpr int kSideWidth = 260;

struct ChannelButton
{
    TextureChannels channels;
    const char* label;
    const char* hint;
};

/// RGB first: it is what a picture is opened for, the single channels are the
/// second look at it.
constexpr std::array<ChannelButton, 5> kChannelButtons{{
    {TextureChannels::Rgb, "RGB", "Colour over the transparency board"},
    {TextureChannels::Red, "R", "Red channel as grey levels"},
    {TextureChannels::Green, "G", "Green channel as grey levels"},
    {TextureChannels::Blue, "B", "Blue channel as grey levels"},
    {TextureChannels::Alpha, "A", "Alpha channel as the mask it is"},
}};

QString sizeText(u32 width, u32 height)
{
    return QStringLiteral("%1 x %2").arg(width).arg(height);
}

} // namespace

TextureDocument::TextureDocument(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_view = new TextureView;

    m_title = new QLabel;
    m_title->setWordWrap(true);
    m_title->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));

    m_placeholder = new QLabel(QStringLiteral("No picture open"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setWordWrap(true);

    m_info = new QTreeWidget;
    m_info->setHeaderLabels({QStringLiteral("Property"), QStringLiteral("Value")});
    m_info->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_info->header()->setStretchLastSection(true);
    m_info->setRootIsDecorated(false);
    m_info->setAlternatingRowColors(true);

    m_mip = new QComboBox;
    m_mip->setToolTip(QStringLiteral("Mip level; the record stores its own chain"));
    m_face = new QComboBox;
    m_face->setToolTip(QStringLiteral("Face of the cube map, in the order the record stores the six chains"));
    m_faceLabel = new QLabel(QStringLiteral("Face"));

    auto* channelBox = new QGroupBox(QStringLiteral("Channels"));
    auto* channelRow = new QHBoxLayout(channelBox);
    channelRow->setContentsMargins(6, 4, 6, 4);
    m_channels = new QButtonGroup(this);
    for (const ChannelButton& button : kChannelButtons) {
        auto* radio = new QRadioButton(QString::fromLatin1(button.label));
        radio->setToolTip(QString::fromLatin1(button.hint));
        radio->setChecked(button.channels == TextureChannels::Rgb);
        m_channels->addButton(radio, static_cast<int>(button.channels));
        channelRow->addWidget(radio);
    }
    channelRow->addStretch(1);

    m_zoom = new QLabel;
    m_zoom->setObjectName(QStringLiteral("hint"));
    auto* fit = new QToolButton;
    fit->setText(QStringLiteral("Fit"));
    fit->setToolTip(QStringLiteral("Show the whole picture, never above 100%"));
    auto* actual = new QToolButton;
    actual->setText(QStringLiteral("1:1"));
    actual->setToolTip(QStringLiteral("One texel per screen pixel"));
    auto* zoomRow = new QHBoxLayout;
    zoomRow->setContentsMargins(0, 0, 0, 0);
    zoomRow->addWidget(fit);
    zoomRow->addWidget(actual);
    zoomRow->addStretch(1);
    zoomRow->addWidget(m_zoom);

    auto* levels = new QHBoxLayout;
    levels->setContentsMargins(0, 0, 0, 0);
    levels->addWidget(new QLabel(QStringLiteral("Mip")));
    levels->addWidget(m_mip, 1);
    levels->addWidget(m_faceLabel);
    levels->addWidget(m_face, 1);

    auto* side = new QVBoxLayout;
    side->setContentsMargins(4, 4, 4, 4);
    side->setSpacing(6);
    side->addWidget(m_title);
    side->addWidget(m_placeholder);
    side->addWidget(m_info, 1);
    side->addLayout(levels);
    side->addWidget(channelBox);
    side->addLayout(zoomRow);
    addReplace(*side);
    auto* sideWidget = new QWidget;
    sideWidget->setLayout(side);
    sideWidget->setFixedWidth(kSideWidth);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_view, 1);
    layout->addWidget(sideWidget);

    connectContext();
    connect(m_mip, &QComboBox::currentIndexChanged, this, [this](int) { compose(true); });
    connect(m_face, &QComboBox::currentIndexChanged, this, [this](int) { compose(true); });
    connect(m_channels, &QButtonGroup::idToggled, this, [this](int, bool on) {
        if (on) {
            compose(true);
        }
    });
    connect(fit, &QToolButton::clicked, m_view, &TextureView::fit);
    connect(actual, &QToolButton::clicked, this, [this]() { m_view->setZoom(1.0f); });
    connect(m_view, &TextureView::zoomChanged, this,
            [this](float zoom) { m_zoom->setText(QStringLiteral("%1%").arg(qRound(zoom * 100.0f))); });

    clear();
}

void TextureDocument::connectContext()
{
    connect(&m_context, &AppContext::textureOpened, this, [this](const QString&) { showTexture(); });
    connect(&m_context, &AppContext::textureReread, this, &TextureDocument::showReread);
    connect(&m_context, &AppContext::textureClosed, this, &TextureDocument::clear);
    connect(&m_context, &AppContext::projectClosed, this, &TextureDocument::clear);
    connect(&m_context, &AppContext::picturesChanged, this, &TextureDocument::openAdded);
}

void TextureDocument::addReplace(QVBoxLayout& side)
{
    m_replace = new QPushButton(QStringLiteral("Replace from a file..."));
    m_replace->setToolTip(QStringLiteral("A PNG, TGA or DDS file as the picture of this texture, a cube map or an "
                                         "interface picture; a question says what the record keeps and what it takes "
                                         "from the picture. A texture row of the Assets panel dropped on the picture "
                                         "does the same with that texture"));
    side.addWidget(m_replace);
    connect(m_replace, &QPushButton::clicked, this, &TextureDocument::replaceFromFile);
    m_add = new QPushButton(QStringLiteral("Add a texture..."));
    m_add->setToolTip(QStringLiteral("A texture added beside this one: a copy of it under a name of its own, given a "
                                     "picture; a slot of a material names it from the Inspector"));
    side.addWidget(m_add);
    connect(m_add, &QPushButton::clicked, this, &TextureDocument::addFromFile);
    setAcceptDrops(true);
}

TextureChannels TextureDocument::channels() const
{
    const int id = m_channels->checkedId();
    return id < 0 ? TextureChannels::Rgb : static_cast<TextureChannels>(id);
}

void TextureDocument::clear()
{
    m_title->setText(QStringLiteral("No picture open"));
    m_placeholder->setVisible(true);
    m_info->clear();
    m_info->setVisible(false);
    const QSignalBlocker mipBlocker(m_mip);
    const QSignalBlocker faceBlocker(m_face);
    m_mip->clear();
    m_face->clear();
    m_mip->setEnabled(false);
    m_face->setEnabled(false);
    m_faceLabel->setEnabled(false);
    m_replace->setEnabled(false);
    m_add->setEnabled(false);
    m_view->clear();
}

void TextureDocument::showTexture()
{
    describe();
    takeWantedView();
    compose(false);
    // asked for once, for the picture the switch or the tab was given with
    const TextureState wanted = std::exchange(m_wanted, TextureState{});
    if (wanted.zoom && wanted.origin) {
        m_view->setView(*wanted.zoom, QPointF((*wanted.origin)[0], (*wanted.origin)[1]));
    } else if (wanted.zoom) {
        m_view->setZoom(*wanted.zoom);
    }
    if (wanted.replace) {
        // after the picture is on screen, as a click on the button would come
        QTimer::singleShot(0, this, [this, wanted]() { replaceBySwitch(wanted); });
    }
}

void TextureDocument::showReread()
{
    TextureState state = viewState();
    describe();
    state.zoom.reset();
    state.origin.reset();
    m_wanted = state;
    takeWantedView();
    m_wanted = TextureState{};
    compose(true);
}

bool TextureDocument::takesPicture() const
{
    const std::shared_ptr<const AppContext::OpenTexture>& open = m_context.texture();
    return open && !open->recordClass.empty() && m_context.project().has_value();
}

bool TextureDocument::isTexture() const
{
    const std::shared_ptr<const AppContext::OpenTexture>& open = m_context.texture();
    return takesPicture() && open->recordClass == "(61,0,65,0)";
}

bool TextureDocument::isCubeMap() const
{
    const std::shared_ptr<const AppContext::OpenTexture>& open = m_context.texture();
    return takesPicture() && open->recordClass == "(153,0,65,0)";
}

void TextureDocument::replaceFromFile()
{
    if (!takesPicture()) {
        return;
    }
    if (isCubeMap()) {
        const QStringList paths = QFileDialog::getOpenFileNames(
            this, QStringLiteral("Replace the faces of the cube map"), m_pictureFolder,
            QStringLiteral("A DDS cube map, or six pictures ending _posx, _negx, _posy, _negy, _posz, _negz "
                           "(*.png *.tga *.dds);;All files (*)"));
        if (paths.size() == 1) {
            m_pictureFolder = QFileInfo(paths.front()).absolutePath();
            const std::filesystem::path file(paths.front().toStdWString());
            offerPicture(lab::readPictureFile(file, file::toUtf8(file)));
        } else if (!paths.isEmpty()) {
            m_pictureFolder = QFileInfo(paths.front()).absolutePath();
            offerFaceFiles(paths);
        }
        return;
    }
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Replace from a file"), m_pictureFolder,
                                                      QStringLiteral("Pictures (*.png *.tga *.dds);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    m_pictureFolder = QFileInfo(path).absolutePath();
    const std::filesystem::path file(path.toStdWString());
    offerPicture(lab::readPictureFile(file, file::toUtf8(file)));
}

void TextureDocument::addFromFile()
{
    const std::optional<AssetRef>& ref = m_context.textureRef();
    if (!isTexture() || !ref) {
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Add a texture"),
        QStringLiteral("The name of the texture added beside %1, a copy of it given a picture of its own:")
            .arg(QString::fromStdString(ref->name)),
        QLineEdit::Normal, QStringLiteral("%1 added").arg(QFileInfo(QString::fromStdString(ref->name)).baseName()),
        &ok);
    if (!ok || name.trimmed().isEmpty()) {
        return;
    }
    const QString path =
        QFileDialog::getOpenFileName(this, QStringLiteral("The picture of the texture added"), m_pictureFolder,
                                     QStringLiteral("Pictures (*.png *.tga *.dds);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    m_pictureFolder = QFileInfo(path).absolutePath();
    m_addNext = name.trimmed().toStdString();
    const std::filesystem::path file(path.toStdWString());
    offerPicture(lab::readPictureFile(file, file::toUtf8(file)));
}

void TextureDocument::replaceBySwitch(const TextureState& wanted)
{
    const std::string& replace = *wanted.replace;
    const std::optional<project::ProjectFile>& session = m_context.project();
    if (!takesPicture() || !session) {
        log::warning("texture", "replace={}: the open picture is no picture record of a pack", replace);
        return;
    }
    m_confirmNext = wanted.confirm;
    m_formNext = wanted.form;
    m_addNext = wanted.add;
    if (replace.starts_with('@') && replace.find("|@") != std::string::npos) {
        QStringList paths;
        for (const QString& part : QString::fromStdString(replace).split(QLatin1Char('|'), Qt::SkipEmptyParts)) {
            paths.push_back(part.startsWith(QLatin1Char('@')) ? part.mid(1) : part);
        }
        offerFaces(paths);
        return;
    }
    if (replace.starts_with('@')) {
        const std::filesystem::path file = file::fromUtf8(replace.substr(1));
        offerPicture(lab::readPictureFile(file, file::toUtf8(file)));
        return;
    }
    const size_t bar = replace.rfind('|');
    if (bar == std::string::npos) {
        m_confirmNext = false;
        log::warning("texture", "replace={}: @<file>, six @<file> joined by | or <file>|<chunk>", replace);
        return;
    }
    offerPicture(lab::readGameTexture(session->gameRoot, m_context.editKey(file::fromUtf8(replace.substr(0, bar))),
                                      replace.substr(bar + 1)));
}

void TextureDocument::offerFaceFiles(const QStringList& paths)
{
    std::vector<std::string> names;
    for (const QString& path : paths) {
        names.push_back(QFileInfo(path).fileName().toStdString());
    }
    Result<std::vector<size_t>> order = cubeFaceOrder(names);
    if (!order) {
        QMessageBox::warning(
            this, QStringLiteral("Replace the faces"),
            QStringLiteral("The faces are not replaced: %1").arg(QString::fromStdString(order.error().message)));
        return;
    }
    QStringList ordered;
    for (const size_t index : *order) {
        ordered.push_back(paths[static_cast<qsizetype>(index)]);
    }
    offerFaces(ordered);
}

void TextureDocument::offerFaces(const QStringList& paths)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Texture;
    for (const QString& path : paths) {
        const std::filesystem::path file(path.toStdWString());
        Result<lab::TexturePicture> face = lab::readPictureFile(file, file::toUtf8(file));
        if (!face) {
            m_confirmNext = false;
            QMessageBox::warning(
                this, QStringLiteral("Replace the faces"),
                QStringLiteral("The faces are not replaced: %1").arg(QString::fromStdString(face.error().message)));
            return;
        }
        request.faces.push_back(std::make_shared<const lab::TexturePicture>(std::move(*face)));
    }
    offerRequest(std::move(request));
}

void TextureDocument::offerPicture(Result<lab::TexturePicture> picture)
{
    if (!picture) {
        m_confirmNext = false;
        m_addNext.reset();
        QMessageBox::warning(
            this, QStringLiteral("Replace the picture"),
            QStringLiteral("The picture is not replaced: %1").arg(QString::fromStdString(picture.error().message)));
        return;
    }
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Texture;
    request.picture = std::make_shared<const lab::TexturePicture>(std::move(*picture));
    offerRequest(std::move(request));
}

void TextureDocument::offerRequest(lab::EditRequest request)
{
    const bool confirm = std::exchange(m_confirmNext, false);
    const lab::TextureForm form = std::exchange(m_formNext, lab::TextureForm{});
    const std::optional<std::string> add = std::exchange(m_addNext, std::nullopt);
    const std::optional<AssetRef>& ref = m_context.textureRef();
    if (!m_context.texture() || !ref) {
        return;
    }
    request.locator = lab::EditLocator::record(ref->chunk);
    if (isTexture()) {
        request.form = form;
        offerTexture(std::move(request), *ref, confirm, add);
        return;
    }
    const ReplaceOffer offer = recordOffer(request, *ref);
    if (!askOffer(offer, confirm, ref->name)) {
        return;
    }
    m_context.applyEdit(ref->file, std::move(request));
}

bool TextureDocument::askOffer(const ReplaceOffer& offer, bool confirm, const std::string& name)
{
    if (!offer.refusal.empty()) {
        log::warning("texture", "{}: not replaced: {}", name, offer.refusal);
        QMessageBox::warning(
            this, QStringLiteral("Replace the picture"),
            QStringLiteral("The picture is not replaced: %1").arg(QString::fromStdString(offer.refusal)));
        return false;
    }
    if (confirm) {
        return true;
    }
    QMessageBox box(QMessageBox::Question, QStringLiteral("Replace the picture"), QString::fromStdString(offer.text),
                    QMessageBox::NoButton, this);
    QPushButton* yes = box.addButton(QStringLiteral("Replace"), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(yes);
    box.exec();
    return box.clickedButton() == yes;
}

void TextureDocument::offerTexture(lab::EditRequest request, const AssetRef& ref, bool confirm,
                                   const std::optional<std::string>& add)
{
    Result<OfferInput> input = offerInputOf(*request.picture, ref);
    if (!input) {
        askOffer(ReplaceOffer{input.error().message, {}}, true, ref.name);
        return;
    }
    if (add) {
        // the copy has the shape of the texture copied and the name given
        input->target.name = *add;
    }
    if (!confirm) {
        ReplaceDialog dialog(*input, request.form, this);
        if (add) {
            dialog.setWindowTitle(QStringLiteral("The picture of %1").arg(QString::fromStdString(*add)));
        }
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        request.form = dialog.form();
    } else if (const ReplaceOffer offer = formOffer(*input, request.form); !offer.refusal.empty()) {
        askOffer(offer, true, ref.name);
        return;
    }
    if (!add) {
        m_context.applyEdit(ref.file, std::move(request));
        return;
    }
    addTexture(std::move(request), ref, *add);
}

void TextureDocument::addTexture(lab::EditRequest picture, const AssetRef& ref, const std::string& name)
{
    Result<lab::EditableFile> file = editableOf(ref);
    Result<std::string> chunk = file ? lab::nextChunkBeside(*file, ref.chunk) : Result<std::string>(file.error());
    if (!chunk) {
        askOffer(ReplaceOffer{chunk.error().message, {}}, true, ref.name);
        return;
    }
    lab::EditRequest copy;
    copy.kind = lab::EditRequest::Kind::Copy;
    copy.locator = lab::EditLocator::record(ref.chunk);
    copy.newChunk = *chunk;
    copy.newName = name;
    picture.locator = lab::EditLocator::record(*chunk);
    // the document turns to the texture added once the pack shows it
    m_openAfterStep = AssetRef{AssetKind::Texture, ref.file, *chunk, name};
    m_context.applyEditBatch(ref.file, str::format("texture {} added", name), {std::move(copy), std::move(picture)});
}

void TextureDocument::openAdded(const QString& file)
{
    if (m_openAfterStep && m_context.editKey(m_openAfterStep->file) == file.toStdString()) {
        const AssetRef added = *std::exchange(m_openAfterStep, std::nullopt);
        m_context.openAssetAs(added, TabUse::Step);
    }
}

Result<lab::EditableFile> TextureDocument::editableOf(const AssetRef& ref) const
{
    // the pack as the session of its pack holds it, or as installed
    if (const EditSessions::Session session = m_context.editSession(ref.file)) {
        return session->file();
    }
    const project::Catalog* catalog = m_context.catalog();
    const project::AssetEntry* entry = catalog ? catalog->find(ref) : nullptr;
    if (entry == nullptr) {
        return Error(str::format("{} is not in the catalog", ref.toString()));
    }
    const Result<std::shared_ptr<const container::Pack>> pack = m_context.packs().open(entry->file);
    if (!pack) {
        return pack.error();
    }
    const ByteSpan bytes = (*pack)->bytes();
    return lab::openEditable(Bytes(bytes.begin(), bytes.end()), file::extension(entry->file));
}

Result<OfferInput> TextureDocument::offerInputOf(const lab::TexturePicture& picture, const AssetRef& ref) const
{
    Result<lab::EditableFile> file = editableOf(ref);
    Result<lab::TextureTarget> target =
        file ? lab::textureTarget(*file, ref.chunk) : Result<lab::TextureTarget>(file.error());
    Result<image::Image> image = target ? lab::pictureImage(picture) : Result<image::Image>(target.error());
    if (!image) {
        return image.error();
    }
    OfferInput out;
    out.target = std::move(*target);
    out.picture = std::move(*image);
    out.pictureName = picture.text();
    Result<container::Pack> pack = container::Pack::fromMemory(Bytes(file->bytes().begin(), file->bytes().end()));
    out.uses = pack ? lab::textureUses(*pack, ref.chunk) : std::set<lab::TextureUse>{};
    out.normalMapOf = pack ? lab::normalMapReaders(*pack, ref.chunk) : std::vector<std::string>{};
    return out;
}

ReplaceOffer TextureDocument::recordOffer(const lab::EditRequest& request, const AssetRef& ref) const
{
    std::vector<image::Image> pictures;
    for (const lab::TexturePicture* picture : request.pictures()) {
        Result<image::Image> image = lab::pictureImage(*picture);
        if (!image) {
            return ReplaceOffer{image.error().message, {}};
        }
        pictures.push_back(std::move(*image));
    }
    Result<lab::EditableFile> file = editableOf(ref);
    if (!file || pictures.empty()) {
        return ReplaceOffer{file ? std::string("no picture") : file.error().message, {}};
    }
    const std::string source =
        request.faces.empty() ? request.picture->text() : str::format("{} pictures", request.faces.size());
    if (isCubeMap()) {
        Result<lab::CubeTarget> target = lab::cubeTarget(*file, ref.chunk);
        Result<lab::CubePlan> plan = target ? lab::planCube(*target, pictures) : Result<lab::CubePlan>(target.error());
        std::vector<std::string> names;
        for (const std::shared_ptr<const lab::TexturePicture>& face : request.faces) {
            names.push_back(file::toUtf8(file::fromUtf8(face->text()).filename()));
        }
        return plan ? ReplaceOffer{{},
                                   str::format("The six faces of {} are replaced: {}. The cube map keeps its size, "
                                               "format and levels. The faces take {}.",
                                               ref.name, lab::cubePlanText(*plan, source), cubeFacesText(names))}
                    : ReplaceOffer{plan.error().message, {}};
    }
    Result<lab::InterfaceTarget> target = lab::interfaceTarget(*file, ref.chunk);
    Result<lab::InterfacePlan> plan =
        target && pictures.size() == 1
            ? lab::planInterfacePicture(*target, pictures.front())
            : Result<lab::InterfacePlan>(target ? Error("an interface picture takes one picture") : target.error());
    return plan
               ? ReplaceOffer{{},
                              str::format("The picture of {} ({}) is replaced: {}. It keeps its size and format.",
                                          ref.name, lab::interfaceText(*target), lab::interfacePlanText(*plan, source))}
               : ReplaceOffer{plan.error().message, {}};
}

void TextureDocument::dragEnterEvent(QDragEnterEvent* event)
{
    if (textureRefOf(event->mimeData()) && takesPicture()) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void TextureDocument::dragMoveEvent(QDragMoveEvent* event)
{
    if (textureRefOf(event->mimeData()) && takesPicture()) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void TextureDocument::dropEvent(QDropEvent* event)
{
    const std::optional<AssetRef> dropped = textureRefOf(event->mimeData());
    const std::optional<project::ProjectFile>& session = m_context.project();
    if (!dropped || !takesPicture() || !session) {
        event->ignore();
        return;
    }
    event->acceptProposedAction();
    // the question waits for the drag of the system to end
    const std::filesystem::path root = session->gameRoot;
    const std::string pack = m_context.editKey(dropped->file);
    QTimer::singleShot(0, this, [this, root, pack, chunk = dropped->chunk]() {
        offerPicture(lab::readGameTexture(root, pack, chunk));
    });
}

void TextureDocument::applyView(const QString& settings)
{
    const ReadState<TextureState> read = readTextureSwitch(settings.toStdString());
    for (const std::string& problem : read.problems) {
        log::warning("app", "{}", problem);
    }
    wantView(read.state);
}

void TextureDocument::wantView(const TextureState& state)
{
    m_wanted = state;
}

TextureState TextureDocument::viewState() const
{
    TextureState state;
    state.channel = channels();
    state.face = m_face->currentIndex();
    state.mip = m_mip->currentIndex();
    if (!m_view->fitted()) {
        state.zoom = m_view->zoom();
        state.origin = std::array<double, 2>{m_view->origin().x(), m_view->origin().y()};
    }
    return state;
}

void TextureDocument::takeWantedView()
{
    const QSignalBlocker mipBlocker(m_mip);
    const QSignalBlocker faceBlocker(m_face);
    const QSignalBlocker channelBlocker(m_channels);
    if (m_wanted.face && m_face->count() > 0) {
        m_face->setCurrentIndex(std::clamp(*m_wanted.face, 0, m_face->count() - 1));
    }
    if (m_wanted.mip && m_mip->count() > 0) {
        m_mip->setCurrentIndex(std::clamp(*m_wanted.mip, 0, m_mip->count() - 1));
    }
    if (m_wanted.channel) {
        if (QAbstractButton* button = m_channels->button(static_cast<int>(*m_wanted.channel))) {
            button->setChecked(true);
        }
    }
}

void TextureDocument::addRow(const QString& key, const QString& value)
{
    auto* item = new QTreeWidgetItem(m_info, {key, value});
    item->setToolTip(1, value);
}

void TextureDocument::describe()
{
    const std::shared_ptr<const AppContext::OpenTexture>& open = m_context.texture();
    if (!open) {
        clear();
        return;
    }
    const image::Image& picture = open->image;
    const std::optional<AssetRef>& ref = m_context.textureRef();

    m_title->setText(QString::fromStdString(ref ? ref->name : picture.name));
    m_placeholder->setVisible(false);
    m_info->setVisible(true);
    m_info->clear();
    if (ref) {
        addRow(QStringLiteral("File"), QString::fromStdWString(ref->file.filename().wstring()));
        if (!ref->chunk.empty()) {
            addRow(QStringLiteral("Chunk"), QString::fromStdString(ref->chunk));
        }
    }
    if (!open->recordClass.empty()) {
        addRow(QStringLiteral("Class"), QString::fromStdString(open->recordClass));
        addRow(QStringLiteral("Picture"),
               open->edited ? QStringLiteral("held by the edit session of the pack") : QStringLiteral("as installed"));
    }
    addRow(QStringLiteral("Source"), QString::fromLatin1(image::sourceFormatName(picture.source)));
    addRow(QStringLiteral("Stored as"), QString::fromLatin1(image::pixelFormatName(picture.format)));
    addRow(QStringLiteral("Size"), sizeText(picture.width, picture.height));
    addRow(QStringLiteral("Mips"), QString::number(picture.mipCount()));
    addRow(QStringLiteral("Faces"),
           picture.cubeMap ? QStringLiteral("%1 (cube map)").arg(picture.faces()) : QString::number(picture.faces()));
    if (picture.colourKey) {
        // the loader has already turned that colour transparent; the value is
        // the one the record names, in the 565 it is stored as
        addRow(QStringLiteral("Colour key"),
               QStringLiteral("0x%1").arg(
                   QString::number(*picture.colourKey, 16).toUpper().rightJustified(4, QLatin1Char('0'))));
    }

    const QSignalBlocker mipBlocker(m_mip);
    const QSignalBlocker faceBlocker(m_face);
    m_mip->clear();
    for (u32 mip = 0; mip < picture.mipCount(); ++mip) {
        const image::MipLevel* level = picture.level(0, mip);
        m_mip->addItem(QStringLiteral("%1 - %2").arg(mip).arg(sizeText(level->width, level->height)), mip);
    }
    m_mip->setEnabled(picture.mipCount() > 1);
    m_face->clear();
    for (u32 face = 0; face < picture.faces(); ++face) {
        m_face->addItem(QStringLiteral("Face %1").arg(face), face);
    }
    m_face->setEnabled(picture.cubeMap);
    m_faceLabel->setEnabled(picture.cubeMap);
    m_replace->setEnabled(takesPicture());
    m_add->setEnabled(isTexture());
}

void TextureDocument::compose(bool keepView)
{
    const std::shared_ptr<const AppContext::OpenTexture>& open = m_context.texture();
    if (!open) {
        m_view->clear();
        return;
    }
    const u32 face = static_cast<u32>(std::max(m_face->currentIndex(), 0));
    const u32 mip = static_cast<u32>(std::max(m_mip->currentIndex(), 0));
    Result<TextureFrame> frame = composeTextureFrame(open->image, face, mip, channels());
    if (!frame) {
        log::error("texture", "{}", frame.error().message);
        m_view->clear();
        return;
    }
    const QImage image(frame->pixels.data(), static_cast<int>(frame->width), static_cast<int>(frame->height),
                       static_cast<int>(frame->width) * 4, QImage::Format_RGBA8888);
    // the frame dies with this call, so the canvas gets its own copy
    m_view->setFrame(image.copy(), keepView);
}

} // namespace th::app
