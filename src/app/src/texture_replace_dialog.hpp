#pragma once

#include "texture_replace.hpp"

#include <th/lab/texture_forms.hpp>

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;

namespace th::app {

/// The question of a replace of a texture record: what will be written, said
/// by formOffer(), and what the replace keeps and takes from the picture. The
/// record is kept as it is unless a choice says otherwise: the size of the
/// picture, a format, the whole chain or the top level alone, each offered
/// where the game holds such a texture for its use (formChoices()), and the
/// turn of a normal map of the blue kind where the picture looks like one.
class ReplaceDialog : public QDialog
{
    Q_OBJECT
public:
    ReplaceDialog(OfferInput input, const lab::TextureForm& initial, QWidget* parent = nullptr);

    /// The form the choices ask.
    [[nodiscard]] lab::TextureForm form() const;

private:
    /// The size, the format, the levels and the turn, set to what `initial` asks
    /// where it is offered.
    void buildChoices(const FormChoices& choices, const lab::TextureForm& initial);
    /// The sentence and the Replace button follow the choices.
    void follow();

    OfferInput m_input;
    FormChoices m_choices;
    QLabel* m_text = nullptr;
    QCheckBox* m_size = nullptr;
    QComboBox* m_format = nullptr;
    QComboBox* m_levels = nullptr;
    QCheckBox* m_turn = nullptr;
    QPushButton* m_replace = nullptr;
};

} // namespace th::app
