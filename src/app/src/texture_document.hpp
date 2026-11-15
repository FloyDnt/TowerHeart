#pragma once

#include "document_state.hpp"
#include "texture_frame.hpp"

#include <QWidget>

#include <optional>

class QButtonGroup;
class QComboBox;
class QLabel;
class QTreeWidget;

namespace th::app {

class AppContext;
class TextureView;

/// Document of a picture asset: the canvas on the left, the facts of the
/// record and the switches that pick what is drawn on the right. It shares the
/// centre of the window with the model viewport, one at a time.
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

private:
    void showTexture();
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
    /// What the next picture opened is shown with, asked for once.
    TextureState m_wanted;
};

} // namespace th::app
