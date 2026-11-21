#include "texture_replace_dialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace th::app {

namespace {

constexpr int kKept = -1;
constexpr int kWhole = 1;
constexpr int kTop = 2;

QString formatName(image::PixelFormat format)
{
    return QString::fromLatin1(image::pixelFormatName(format));
}

int levelsData(lab::TextureForm::Levels levels)
{
    return levels == lab::TextureForm::Levels::Whole      ? kWhole
           : levels == lab::TextureForm::Levels::TopAlone ? kTop
                                                          : kKept;
}

} // namespace

ReplaceDialog::ReplaceDialog(OfferInput input, const lab::TextureForm& initial, QWidget* parent)
    : QDialog(parent), m_input(std::move(input))
{
    setWindowTitle(tr("Replace the picture"));
    const FormChoices choices = formChoices(m_input);
    m_choices = choices;
    m_text = new QLabel;
    m_text->setWordWrap(true);
    m_text->setMinimumWidth(460);
    buildChoices(choices, initial);
    auto* form = new QFormLayout;
    form->addRow(tr("Size"), m_size);
    form->addRow(tr("Format"), m_format);
    form->addRow(tr("Levels"), m_levels);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    m_replace = buttons->addButton(tr("Replace"), QDialogButtonBox::AcceptRole);
    m_replace->setDefault(true);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_text);
    layout->addLayout(form);
    layout->addWidget(m_turn);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_size, &QCheckBox::toggled, this, &ReplaceDialog::follow);
    connect(m_turn, &QCheckBox::toggled, this, &ReplaceDialog::follow);
    connect(m_format, &QComboBox::currentIndexChanged, this, &ReplaceDialog::follow);
    connect(m_levels, &QComboBox::currentIndexChanged, this, &ReplaceDialog::follow);
    follow();
}

void ReplaceDialog::buildChoices(const FormChoices& choices, const lab::TextureForm& initial)
{
    const lab::TextureTarget& target = m_input.target;
    const u32 width = m_input.picture.empty() ? 0 : m_input.picture.levels.front().width;
    const u32 height = m_input.picture.empty() ? 0 : m_input.picture.levels.front().height;
    m_size = new QCheckBox(tr("Take the size of the picture, %1 x %2").arg(width).arg(height));
    m_size->setEnabled(choices.pictureSize);
    m_size->setChecked(choices.pictureSize && initial.size == lab::TextureForm::Size::Picture);
    m_size->setToolTip(choices.pictureSizeNote.empty()
                           ? tr("The record keeps %1 x %2 unless this is on").arg(target.width).arg(target.height)
                           : QString::fromStdString(choices.pictureSizeNote));
    m_format = new QComboBox;
    m_format->addItem(tr("Keep %1").arg(formatName(target.format)), kKept);
    for (const image::PixelFormat format : choices.formats) {
        if (format != target.format) {
            m_format->addItem(formatName(format), static_cast<int>(format));
        }
    }
    if (initial.format) {
        m_format->setCurrentIndex(std::max(0, m_format->findData(static_cast<int>(*initial.format))));
    }
    m_format->setToolTip(tr("The formats the game holds for what names this texture"));
    m_levels = new QComboBox;
    const size_t stored = target.levels.size();
    m_levels->addItem(stored == lab::wholeChain(target.width, target.height) ? tr("As stored: the whole chain")
                      : stored == 1                                          ? tr("As stored: the top level alone")
                                                                             : tr("As stored: %1 levels").arg(stored),
                      kKept);
    if (choices.wholeChain) {
        m_levels->addItem(tr("The whole chain, down to one texel"), kWhole);
    }
    if (choices.topAlone) {
        m_levels->addItem(tr("The top level alone"), kTop);
    }
    m_levels->setCurrentIndex(std::max(0, m_levels->findData(levelsData(initial.levels))));
    m_turn = new QCheckBox(tr("Turn the normal map of the blue kind into the layout of the game (x into the alpha)"));
    m_turn->setHidden(!choices.blueNormal);
    m_turn->setChecked(choices.blueNormal && initial.turnNormal);
}

lab::TextureForm ReplaceDialog::form() const
{
    lab::TextureForm out;
    out.size = m_size->isChecked() ? lab::TextureForm::Size::Picture : lab::TextureForm::Size::Kept;
    const int format = m_format->currentData().toInt();
    if (format != kKept) {
        out.format = static_cast<image::PixelFormat>(format);
    }
    const int levels = m_levels->currentData().toInt();
    out.levels = levels == kWhole ? lab::TextureForm::Levels::Whole
                 : levels == kTop ? lab::TextureForm::Levels::TopAlone
                                  : lab::TextureForm::Levels::Kept;
    out.turnNormal = !m_turn->isHidden() && m_turn->isEnabled() && m_turn->isChecked();
    return out;
}

void ReplaceDialog::follow()
{
    // the turn is offered where the format the record takes holds an alpha
    const image::PixelFormat format = form().format.value_or(m_input.target.format);
    const bool turn = offersTurn(m_choices, format);
    if (!turn) {
        const QSignalBlocker blocker(m_turn);
        m_turn->setChecked(false);
    }
    m_turn->setEnabled(turn);
    m_turn->setToolTip(
        turn ? QString()
             : tr("%1 holds no alpha for x: pick a format with one to turn the normal map").arg(formatName(format)));
    const ReplaceOffer offer = formOffer(m_input, form());
    m_text->setText(offer.refusal.empty()
                        ? QString::fromStdString(offer.text)
                        : tr("The picture does not go so: %1").arg(QString::fromStdString(offer.refusal)));
    m_replace->setEnabled(offer.refusal.empty());
}

} // namespace th::app
