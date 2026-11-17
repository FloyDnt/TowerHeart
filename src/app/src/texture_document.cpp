#include "texture_document.hpp"

#include "app_context.hpp"
#include "template_drag.hpp"
#include "texture_replace.hpp"
#include "texture_view.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit_session.hpp>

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
}

void TextureDocument::addReplace(QVBoxLayout& side)
{
    m_replace = new QPushButton(QStringLiteral("Replace from a file..."));
    m_replace->setToolTip(QStringLiteral("A PNG, TGA or DDS file as the picture of this texture, scaled to its size "
                                         "and encoded into its format; a texture row of the Assets panel dropped on "
                                         "the picture does the same with that texture"));
    side.addWidget(m_replace);
    connect(m_replace, &QPushButton::clicked, this, &TextureDocument::replaceFromFile);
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
        QTimer::singleShot(0, this, [this, replace = *wanted.replace, confirm = wanted.confirm]() {
            replaceBySwitch(replace, confirm);
        });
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
    return open && open->recordClass == "(61,0,65,0)" && m_context.project().has_value();
}

std::vector<std::string> TextureDocument::normalMapsOf(const AssetRef& ref) const
{
    const project::Catalog* catalog = m_context.catalog();
    const project::AssetEntry* entry = catalog ? catalog->find(ref) : nullptr;
    if (entry == nullptr) {
        return {};
    }
    const Result<std::shared_ptr<const container::Pack>> pack = m_context.packs().open(entry->file);
    return pack ? lab::normalMapReaders(**pack, ref.chunk) : std::vector<std::string>{};
}

void TextureDocument::replaceFromFile()
{
    if (!takesPicture()) {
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

void TextureDocument::replaceBySwitch(const std::string& replace, bool confirm)
{
    const std::optional<project::ProjectFile>& session = m_context.project();
    if (!takesPicture() || !session) {
        log::warning("texture", "replace={}: the open picture is no texture record of a pack", replace);
        return;
    }
    m_confirmNext = confirm;
    if (replace.starts_with('@')) {
        const std::filesystem::path file = file::fromUtf8(replace.substr(1));
        offerPicture(lab::readPictureFile(file, file::toUtf8(file)));
        return;
    }
    const size_t bar = replace.rfind('|');
    if (bar == std::string::npos) {
        m_confirmNext = false;
        log::warning("texture", "replace={}: @<file> or <file>|<chunk>", replace);
        return;
    }
    offerPicture(lab::readGameTexture(session->gameRoot, m_context.editKey(file::fromUtf8(replace.substr(0, bar))),
                                      replace.substr(bar + 1)));
}

void TextureDocument::offerPicture(Result<lab::TexturePicture> picture)
{
    const bool confirm = std::exchange(m_confirmNext, false);
    const std::optional<AssetRef>& ref = m_context.textureRef();
    if (!m_context.texture() || !ref) {
        return;
    }
    const ReplaceOffer offer = offerFor(picture, *ref);
    if (!offer.refusal.empty()) {
        log::warning("texture", "{}: not replaced: {}", ref->name, offer.refusal);
        QMessageBox::warning(
            this, QStringLiteral("Replace the picture"),
            QStringLiteral("The picture is not replaced: %1").arg(QString::fromStdString(offer.refusal)));
        return;
    }
    if (!confirm) {
        QMessageBox box(QMessageBox::Question, QStringLiteral("Replace the picture"),
                        QString::fromStdString(offer.text), QMessageBox::NoButton, this);
        QPushButton* yes = box.addButton(QStringLiteral("Replace"), QMessageBox::AcceptRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(yes);
        box.exec();
        if (box.clickedButton() != yes) {
            return;
        }
    }
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Texture;
    request.locator = lab::EditLocator::record(ref->chunk);
    request.picture = std::make_shared<const lab::TexturePicture>(std::move(*picture));
    m_context.applyEdit(ref->file, std::move(request));
}

Result<lab::TextureTarget> TextureDocument::targetOf(const AssetRef& ref) const
{
    // the texture as the session of its pack will find it, or as installed
    if (const EditSessions::Session session = m_context.editSession(ref.file)) {
        return lab::textureTarget(session->file(), ref.chunk);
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
    Result<lab::EditableFile> file = lab::openEditable(Bytes(bytes.begin(), bytes.end()), file::extension(entry->file));
    if (!file) {
        return file.error();
    }
    return lab::textureTarget(*file, ref.chunk);
}

ReplaceOffer TextureDocument::offerFor(const Result<lab::TexturePicture>& picture, const AssetRef& ref) const
{
    if (!picture) {
        return ReplaceOffer{picture.error().message, {}};
    }
    Result<lab::TextureTarget> target = targetOf(ref);
    if (!target) {
        return ReplaceOffer{target.error().message, {}};
    }
    Result<image::Image> image = lab::pictureImage(*picture);
    if (!image) {
        return ReplaceOffer{image.error().message, {}};
    }
    // the rule the session writes by: the question says what the step will do
    return replaceOffer(*target, lab::fitPicture(*target, *image), picture->text(), normalMapsOf(ref));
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
