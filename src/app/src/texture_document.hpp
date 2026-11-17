#pragma once

#include "document_state.hpp"
#include "texture_frame.hpp"
#include "texture_replace.hpp"

#include <th/core/asset.hpp>
#include <th/core/result.hpp>
#include <th/lab/texture_edit.hpp>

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
    /// The open picture is a texture record, which takes a new picture.
    [[nodiscard]] bool takesPicture() const;
    void replaceFromFile();
    /// The picture --texture replace= names, offered as a picked file or a
    /// dropped texture would be.
    void replaceBySwitch(const std::string& replace, bool confirm);
    /// The question that says what the picture makes of the texture, then the
    /// step; a refusal says why instead.
    void offerPicture(Result<lab::TexturePicture> picture);
    /// The open texture as the session of its pack finds it, or as installed.
    [[nodiscard]] Result<lab::TextureTarget> targetOf(const AssetRef& ref) const;
    /// What the picture makes of the texture of `ref`, or why it does not go.
    [[nodiscard]] ReplaceOffer offerFor(const Result<lab::TexturePicture>& picture, const AssetRef& ref) const;
    /// The materials of the pack of the open texture that read it as a normal map.
    [[nodiscard]] std::vector<std::string> normalMapsOf(const AssetRef& ref) const;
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
    /// The folder the last picture file was picked in.
    QString m_pictureFolder;
    /// The next offer makes its step without the question (--texture confirm=1).
    bool m_confirmNext = false;
    /// What the next picture opened is shown with, asked for once.
    TextureState m_wanted;
};

} // namespace th::app
