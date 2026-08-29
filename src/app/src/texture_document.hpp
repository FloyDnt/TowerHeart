#pragma once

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
    /// --texture switch spells them: "channel=rgb|r|g|b|a", "face=3", "mip=2"
    /// and "zoom=800" or "zoom=fit". The channel moves its button right away;
    /// the face, the mip and the zoom land on the next picture opened, which
    /// is the one the switch was given for. An unknown entry is reported and
    /// left out.
    void applyView(const QString& settings);

private:
    void showTexture();
    void clear();
    /// Fills the mip and face lists and the fact table from the open picture.
    void describe();
    /// Composes the level the switches name and hands it to the canvas.
    /// `keepView` holds zoom and pan, which is what changing a switch wants.
    void compose(bool keepView);
    void addRow(const QString& key, const QString& value);
    /// Moves the lists onto what applyView() asked for and forgets the ask.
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
    std::optional<int> m_wantedFace;
    std::optional<int> m_wantedMip;
    std::optional<float> m_wantedZoom;
};

} // namespace th::app
