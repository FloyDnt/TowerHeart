#pragma once

#include "document_state.hpp"
#include "texture_frame.hpp"
#include "texture_replace.hpp"

#include <th/core/asset.hpp>
#include <th/core/result.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/texture_edit.hpp>

#include <QStringList>
#include <QWidget>

#include <optional>
#include <string>
#include <vector>

class QButtonGroup;
class QComboBox;
class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;
class QLabel;
class QPushButton;
class QTreeWidget;
class QVBoxLayout;

namespace th::app {

class AppContext;
class TextureView;

/// Document of a picture asset: the canvas on the left, the facts of the
/// record and the switches that pick what is drawn on the right. It shares the
/// centre of the window with the model viewport, one at a time. A texture
/// record takes a new picture: *Replace from a file...*, or a texture row of
/// the Assets panel dropped on it; a question says what will be written, and
/// the step goes to the edit session of the pack.
class TextureDocument : public QWidget
{
    Q_OBJECT
public:
    explicit TextureDocument(AppContext& context, QWidget* parent = nullptr);

    /// Applies view settings from a comma separated list, the way the
    /// --texture switch spells them (readTextureSwitch()): they land on the
    /// next picture opened, which is the one the switch was given for. An
    /// unknown entry is reported and left out.
    void applyView(const QString& settings);
    /// The next picture opened is shown so: what the state names, the rest as
    /// an opened picture is (fitted, the first face and level); the channel
    /// left unnamed stays as it is. The --texture switch and a tab that comes
    /// back both land here.
    void wantView(const TextureState& state);
    /// How the open picture is shown: the channel, face, level, and the zoom
    /// and scroll unless the picture is fitted.
    [[nodiscard]] TextureState viewState() const;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    /// The signals of the context the document follows.
    void connectContext();
    /// *Replace from a file...* under the switches, and the drops it takes.
    void addReplace(QVBoxLayout& side);
    void showTexture();
    /// The open picture read again after a step: shown with the same level,
    /// face, channel, zoom and scroll.
    void showReread();
    /// The open picture is a picture record of a pack (a texture, a cube map,
    /// an interface picture), which takes a new picture.
    [[nodiscard]] bool takesPicture() const;
    [[nodiscard]] bool isTexture() const;
    [[nodiscard]] bool isCubeMap() const;
    void replaceFromFile();
    /// *Add a texture...*: a name, then a picture, then the question.
    void addFromFile();
    /// The picture --texture replace= names (the form, the name of a texture
    /// added and confirm beside it), offered as a picked file or a dropped
    /// texture would be.
    void replaceBySwitch(const TextureState& wanted);
    /// Six picked files put in the order of a cube map by the ends of their names.
    void offerFaceFiles(const QStringList& paths);
    /// Six pictures, +X to -Z, offered to the cube map.
    void offerFaces(const QStringList& paths);
    /// The question that says what the picture makes of the record, then the
    /// step; a refusal says why instead.
    void offerPicture(Result<lab::TexturePicture> picture);
    void offerRequest(lab::EditRequest request);
    /// A texture: the question with its choices (ReplaceDialog), then the step,
    /// or the batch of a texture added.
    void offerTexture(lab::EditRequest request, const AssetRef& ref, bool confirm,
                      const std::optional<std::string>& add);
    void addTexture(lab::EditRequest picture, const AssetRef& ref, const std::string& name);
    /// The plain question of a cube map or an interface picture; true to go on.
    bool askOffer(const ReplaceOffer& offer, bool confirm, const std::string& name);
    /// The texture added by the last batch opened once its pack shows it.
    void openAdded(const QString& file);
    /// The pack of `ref` as the session of its pack holds it, or as installed.
    [[nodiscard]] Result<lab::EditableFile> editableOf(const AssetRef& ref) const;
    /// What the question of a texture is made from.
    [[nodiscard]] Result<OfferInput> offerInputOf(const lab::TexturePicture& picture, const AssetRef& ref) const;
    /// What the pictures of the request make of a cube map or an interface picture.
    [[nodiscard]] ReplaceOffer recordOffer(const lab::EditRequest& request, const AssetRef& ref) const;
    void clear();
    /// Fills the mip and face lists and the fact table from the open picture.
    void describe();
    /// Composes the level the switches name and hands it to the canvas.
    /// `keepView` holds zoom and pan, which is what changing a switch wants.
    void compose(bool keepView);
    void addRow(const QString& key, const QString& value);
    /// Moves the lists and the channel onto what wantView() asked for.
    void takeWantedView();
    [[nodiscard]] TextureChannels channels() const;

    AppContext& m_context;
    TextureView* m_view = nullptr;
    QLabel* m_title = nullptr;
    QLabel* m_placeholder = nullptr;
    QTreeWidget* m_info = nullptr;
    QComboBox* m_mip = nullptr;
    QComboBox* m_face = nullptr;
    QLabel* m_faceLabel = nullptr;
    QButtonGroup* m_channels = nullptr;
    QLabel* m_zoom = nullptr;
    QPushButton* m_replace = nullptr;
    QPushButton* m_add = nullptr;
    /// The folder the last picture file was picked in.
    QString m_pictureFolder;
    /// The next offer makes its step without the question (--texture confirm=1),
    /// asks the form of the switch, and goes to a texture added under that name.
    bool m_confirmNext = false;
    lab::TextureForm m_formNext;
    std::optional<std::string> m_addNext;
    /// The texture added by a batch, opened once the pack of the step shows it.
    std::optional<AssetRef> m_openAfterStep;
    /// What the next picture opened is shown with, asked for once.
    TextureState m_wanted;
};

} // namespace th::app
