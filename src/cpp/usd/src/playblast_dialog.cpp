#include "usdcc/usd/playblast_dialog.h"

#include "usdcc/core/log.h"
#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/playback.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/stage_sound.h"
#include "usdcc/video/writer.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QThread>

#include <algorithm>
#include <cstddef>
#include <vector>

namespace usdcc::usd {

struct PlayblastDialog::Codecs {
    std::vector<video::CodecState> states;  // as video::codecs(); empty until they are known
};

namespace {

constexpr auto kPatternKey = "Viewport/playblastPattern";
constexpr auto kCodecKey = "Viewport/playblastCodec";
constexpr auto kQualityKey = "Viewport/playblastQuality";
constexpr auto kBitrateKey = "Viewport/playblastBitrate";
constexpr auto kOptionsGroup = "PlayblastOptions";  // ffmpeg's, by PlayblastDialog::choice()

const video::CodecInfo& codecNamed(const QString& name) {
    for (const video::CodecInfo& codec : video::codecs()) {
        if (name == QLatin1String(codec.name)) return codec;
    }
    return video::codecs().front();
}

// The extension of an image or a video that `pattern` ends in, with its dot. Empty: none, as the
// "####" of "shot.####" isn't one.
QString extensionOf(const QString& pattern) {
    static const QRegularExpression known(QStringLiteral(R"(\.(png|jpe?g|tiff?|mp4|mov|mkv)$)"), QRegularExpression::CaseInsensitiveOption);
    return known.match(pattern).captured(0);
}

QString withoutExtension(const QString& pattern) { return pattern.left(pattern.size() - extensionOf(pattern).size()); }

}  // namespace

PlayblastDialog::PlayblastDialog(const Stage& stage, const std::optional<Resolution>& resolution, QSize viewport, QWidget* parent)
    : QDialog(parent),
      m_hasSound(hasSound(stage)),
      m_perSecond(timeCodesPerSecond(stage.usdStage())),
      m_size(resolution ? QSize(resolution->width, resolution->height) : viewport),
      m_imageExtension(QStringLiteral(".png")),
      m_codecs(std::make_shared<Codecs>()) {
    m_size = {std::max(2, m_size.width() / 2 * 2), std::max(2, m_size.height() / 2 * 2)};
    QSettings settings = usdcc::ui::appSettings();
    setWindowTitle(tr("Playblast"));
    auto* form = new QFormLayout(this);

    const TimeRange playing = stage.playbackRange();
    m_start = new QDoubleSpinBox(this);
    m_end = new QDoubleSpinBox(this);
    for (QDoubleSpinBox* spin : {m_start, m_end}) {
        spin->setRange(-1e6, 1e6);
        spin->setDecimals(0);
    }
    m_start->setValue(playing.start);
    m_end->setValue(playing.end);
    m_step = new QDoubleSpinBox(this);
    m_step->setRange(0.1, 1000.0);
    m_step->setDecimals(1);
    m_step->setValue(1.0);
    form->addRow(tr("First frame:"), m_start);
    form->addRow(tr("Last frame:"), m_end);
    form->addRow(tr("Step:"), m_step);

    auto* size = new QLabel(resolution ? QStringLiteral("%1 %2 %3").arg(resolution->width).arg(QChar(0x00D7)).arg(resolution->height)
                                       : tr("As the viewport"),
                            this);
    size->setToolTip(tr("The viewport's resolution, in its options menu"));
    form->addRow(tr("Size:"), size);

    m_file = new QLineEdit(this);
    m_file->setObjectName(QStringLiteral("playblastFile"));
    m_file->setText(settings.value(kPatternKey, QDir(QDir::homePath()).filePath(QStringLiteral("playblast/frame.####.png"))).toString());
    m_file->setToolTip(tr("#### (or <frame>, $F4) is the frame number; PNG, JPEG or TIFF by the extension. Or .mp4, .mov or .mkv, for one video"));
    auto* browseButton = new QPushButton(tr("Browse..."), this);
    auto* fileRow = new QHBoxLayout();
    fileRow->addWidget(m_file, 1);
    fileRow->addWidget(browseButton);
    form->addRow(tr("File:"), fileRow);
    m_sound = new QCheckBox(this);
    form->addRow(tr("Sound:"), m_sound);

    m_video = new QCheckBox(tr("Create a video"), this);
    m_video->setObjectName(QStringLiteral("playblastVideo"));
    m_video->setToolTip(tr("One video of the frames. Off: an image for each"));
    form->addRow(tr("Video:"), m_video);
    m_format = new QComboBox(this);
    m_format->setObjectName(QStringLiteral("playblastFormat"));
    for (const video::CodecInfo& codec : video::codecs()) {
        m_format->addItem(tr("%1 (%2)").arg(QLatin1String(codec.label), QLatin1String(codec.extension)), QLatin1String(codec.name));
    }
    m_format->setToolTip(tr("All but the first are written by an installed ffmpeg (Settings > Viewport > FFmpeg folder)"));
    m_format->setCurrentIndex(std::max(0, m_format->findData(settings.value(kCodecKey))));
    form->addRow(tr("Format:"), m_format);
    m_quality = new QComboBox(this);
    m_quality->setObjectName(QStringLiteral("playblastQuality"));
    m_quality->addItem(tr("Low"), QStringLiteral("low"));
    m_quality->addItem(tr("Medium"), QStringLiteral("medium"));
    m_quality->addItem(tr("High"), QStringLiteral("high"));
    m_quality->addItem(tr("Bitrate, in two passes"), QStringLiteral("bitrate"));
    m_quality->setToolTip(tr("A better one makes a larger file. With a bitrate the file's size is known beforehand, and the video is encoded twice"));
    m_quality->setCurrentIndex(std::max(0, m_quality->findData(settings.value(kQualityKey, QStringLiteral("medium")))));
    form->addRow(tr("Quality:"), m_quality);
    m_bitrate = new QDoubleSpinBox(this);
    m_bitrate->setObjectName(QStringLiteral("playblastBitrate"));
    m_bitrate->setRange(0.1, 1000.0);
    m_bitrate->setDecimals(1);
    m_bitrate->setSuffix(tr(" Mbit/s"));
    m_bitrate->setValue(settings.value(kBitrateKey, 20.0).toDouble());
    form->addRow(tr("Bitrate:"), m_bitrate);

    m_options = new QLineEdit(this);
    m_options->setObjectName(QStringLiteral("playblastOptions"));
    m_options->setPlaceholderText(tr("None: the system writes it, without ffmpeg"));
    m_reset = new QPushButton(tr("Reset"), this);
    m_reset->setObjectName(QStringLiteral("playblastReset"));
    m_reset->setToolTip(tr("usdcc's own options for this format and quality"));
    auto* optionsRow = new QHBoxLayout();
    optionsRow->addWidget(m_options, 1);
    optionsRow->addWidget(m_reset);
    form->addRow(tr("FFmpeg options:"), optionsRow);
    m_problem = new QLabel(this);
    m_problem->setObjectName(QStringLiteral("playblastProblem"));
    m_problem->setWordWrap(true);
    form->addRow(QString(), m_problem);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_playblast = buttons->button(QDialogButtonBox::Ok);
    m_playblast->setText(tr("Playblast"));
    form->addRow(buttons);
    resize(usdcc::ui::scaled::size(640, 10));

    settings.beginGroup(kOptionsGroup);
    for (const QString& key : settings.childKeys()) m_edited.insert(key, settings.value(key).toString());
    settings.endGroup();
    followFile();

    connect(browseButton, &QPushButton::clicked, this, &PlayblastDialog::browse);
    connect(m_sound, &QCheckBox::clicked, this, [this](bool checked) { m_wantsSound = checked; });
    connect(m_step, &QDoubleSpinBox::valueChanged, this, &PlayblastDialog::showState);
    connect(m_file, &QLineEdit::textChanged, this, &PlayblastDialog::followFile);
    connect(m_video, &QCheckBox::toggled, this, &PlayblastDialog::followChoice);
    connect(m_format, &QComboBox::currentIndexChanged, this, &PlayblastDialog::followChoice);
    connect(m_quality, &QComboBox::currentIndexChanged, this, &PlayblastDialog::showState);
    connect(m_bitrate, &QDoubleSpinBox::valueChanged, this, &PlayblastDialog::followBitrate);
    connect(m_options, &QLineEdit::textEdited, this, [this](const QString& text) {
        if (text.trimmed().isEmpty() || text.trimmed() == defaultOptions()) {
            m_edited.remove(choice());
        } else {
            m_edited.insert(choice(), text);
        }
        m_isTyping = true;
        showState();
        m_isTyping = false;
    });
    connect(m_options, &QLineEdit::editingFinished, this, &PlayblastDialog::showState);
    connect(m_reset, &QPushButton::clicked, this, [this]() {
        m_edited.remove(choice());
        showState();
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    findCodecs();
}

PlayblastDialog::~PlayblastDialog() {
    // As long as one codec's trial, at the most.
    *m_stopped = true;
    m_thread->wait();
}

void PlayblastDialog::findCodecs() {
    m_stopped = std::make_shared<std::atomic<bool>>(false);
    auto found = std::make_shared<Codecs>();
    m_thread = QThread::create([found, picture = m_size, folder = ffmpegFolder(), stopped = m_stopped]() {
        usdcc::core::setThreadName("playblast-codecs");
        found->states = video::codecStates({.width = picture.width(), .height = picture.height()}, folder, [stopped]() { return stopped->load(); });
    });
    m_thread->setParent(this);
    connect(m_thread, &QThread::finished, this, [this, found]() {
        m_codecs = found;
        auto* model = qobject_cast<QStandardItemModel*>(m_format->model());
        for (std::size_t i = 0; model && i < found->states.size(); ++i) {
            QStandardItem* item = model->item(static_cast<int>(i));
            item->setEnabled(found->states[i].problem.empty());
            item->setToolTip(QString::fromStdString(found->states[i].problem));
        }
        showState();
        Q_EMIT codecsKnown();
    });
    m_thread->start();
}

void PlayblastDialog::browse() {
    const QString images = tr("Images (*.png *.jpg *.tif)");
    const QString videos = tr("Video (*.mp4 *.mov *.mkv)");
    QString filter = m_video->isChecked() ? videos : images;
    const QString chosen = QFileDialog::getSaveFileName(this, tr("Playblast"), m_file->text(), images + QStringLiteral(";;") + videos, &filter);
    if (!chosen.isEmpty()) m_file->setText(chosen);
}

// Images or a video, and a format that fits, by the file's extension.
void PlayblastDialog::followFile() {
    const QString pattern = m_file->text().trimmed();
    const QString extension = extensionOf(pattern);
    const bool isVideo = isPlayblastVideo(pattern);
    const QSignalBlocker videoBlocker(m_video);
    const QSignalBlocker formatBlocker(m_format);
    m_video->setChecked(isVideo);
    if (isVideo) {
        const auto fits = [&extension](const video::CodecInfo& codec) { return extension.compare(QLatin1String(codec.extension), Qt::CaseInsensitive) == 0; };
        if (!fits(codecNamed(m_format->currentData().toString()))) {
            m_format->setCurrentIndex(m_format->findData(QLatin1String(std::ranges::find_if(video::codecs(), fits)->name)));
        }
    } else if (!extension.isEmpty()) {
        m_imageExtension = extension;
    }
    showState();
}

// The file's name for what was chosen: one for a video, one with a number for images.
void PlayblastDialog::followChoice() {
    const QString pattern = m_file->text().trimmed();
    QString name = withoutExtension(pattern);
    if (m_video->isChecked()) {
        name = playblastVideoFile(name + QLatin1String(codecNamed(m_format->currentData().toString()).extension));
    } else {
        if (isPlayblastVideo(pattern)) name += QStringLiteral(".####");
        name += m_imageExtension;
    }
    const QSignalBlocker blocker(m_file);
    m_file->setText(name);
    showState();
}

// Options that were edited get the bitrate too.
void PlayblastDialog::followBitrate() {
    static const QRegularExpression rate(QStringLiteral(R"(-b:v\s+\S+)"));
    const QString wanted = rate.match(defaultOptions()).captured(0);
    for (auto edited = m_edited.begin(); edited != m_edited.end(); ++edited) {
        if (edited.key().endsWith(QLatin1String(".bitrate"))) edited->replace(rate, wanted);
    }
    showState();
}

bool PlayblastDialog::hasBitrate() const {
    return codecNamed(m_format->currentData().toString()).hasQuality && m_quality->currentData().toString() == QLatin1String("bitrate");
}

QString PlayblastDialog::choice() const {
    const video::CodecInfo& codec = codecNamed(m_format->currentData().toString());
    const QString name = QLatin1String(codec.name);
    return codec.hasQuality ? name + QLatin1Char('.') + m_quality->currentData().toString() : name;
}

QString PlayblastDialog::defaultOptions() const {
    const QString quality = m_quality->currentData().toString();
    const video::Format format{
        .width = m_size.width(),
        .height = m_size.height(),
        .rate = video::rateOf(m_perSecond / m_step->value()),
        .codec = codecNamed(m_format->currentData().toString()).codec,
        .quality = quality == QLatin1String("low") ? video::Quality::Low : quality == QLatin1String("high") ? video::Quality::High
                                                                                                            : video::Quality::Medium,
        .megabits = hasBitrate() ? m_bitrate->value() : 0.0,
    };
    const auto at = static_cast<std::size_t>(m_format->currentIndex());
    return QString::fromStdString(video::ffmpegOptions(format, at < m_codecs->states.size() ? m_codecs->states[at].encoder : 0));
}

void PlayblastDialog::showState() {
    const QString pattern = m_file->text().trimmed();
    const bool fits = soundFits(pattern, m_step->value());
    const bool isVideo = m_video->isChecked();
    m_sound->setEnabled(m_hasSound && fits);
    m_sound->setChecked(m_hasSound && fits && m_wantsSound);
    const QString name = QFileInfo(isVideo ? playblastVideoFile(pattern) : playblastSoundFile(pattern)).fileName();
    m_sound->setText(m_hasSound ? tr("Write the stage's sound to %1").arg(name) : tr("The stage has no sound"));
    m_sound->setToolTip(m_hasSound && !fits ? tr("Only with a step of 1: the images wouldn't fit the sound")
                        : isVideo           ? tr("In the video")
                                            : tr("Beside the images, and exactly as long"));

    const video::CodecInfo& codec = codecNamed(m_format->currentData().toString());
    const bool takesOptions = codec.codec != video::Codec::H264;
    const bool isEdited = takesOptions && m_edited.contains(choice());
    m_format->setEnabled(isVideo);
    m_quality->setEnabled(isVideo && codec.hasQuality);
    m_bitrate->setEnabled(isVideo && hasBitrate());
    m_options->setEnabled(isVideo && takesOptions);
    m_reset->setEnabled(isVideo && isEdited);
    const QString shown = isEdited ? m_edited.value(choice()) : defaultOptions();
    if (m_options->text() != shown && !m_isTyping) {
        m_options->setText(shown);
        m_options->setCursorPosition(0);
    }
    m_options->setToolTip(!takesOptions  ? tr("This format takes none. H.264, x264 does")
                          : hasBitrate() ? tr("What ffmpeg is given for the picture, with -pass 1 and then -pass 2. It can be edited, for this format and quality")
                                         : tr("What ffmpeg is given for the picture. It can be edited, for this format and quality"));

    // Edited options can name another encoder: the playblast tries those itself.
    const auto at = static_cast<std::size_t>(m_format->currentIndex());
    const QString problem = isVideo && !isEdited && at < m_codecs->states.size() ? QString::fromStdString(m_codecs->states[at].problem) : QString();
    m_problem->setText(problem);
    m_problem->setVisible(!problem.isEmpty());
    m_playblast->setEnabled(!pattern.isEmpty() && problem.isEmpty());
}

PlayblastOptions PlayblastDialog::options() const {
    PlayblastOptions options;
    options.frames = {m_start->value(), m_end->value()};
    options.step = m_step->value();
    options.pattern = m_file->text().trimmed();
    options.sound = m_sound->isChecked();
    if (!m_video->isChecked()) return options;
    options.codec = m_format->currentData().toString();
    if (hasBitrate()) {
        options.bitrate = m_bitrate->value();
    } else {
        options.quality = codecNamed(options.codec).hasQuality ? m_quality->currentData().toString() : options.quality;
    }
    options.ffmpegOptions = m_edited.value(choice());
    return options;
}

void PlayblastDialog::accept() {
    QSettings settings = usdcc::ui::appSettings();
    settings.setValue(kPatternKey, m_file->text().trimmed());
    settings.setValue(kCodecKey, m_format->currentData());
    settings.setValue(kQualityKey, m_quality->currentData());
    settings.setValue(kBitrateKey, m_bitrate->value());
    settings.remove(kOptionsGroup);
    settings.beginGroup(kOptionsGroup);
    for (auto edited = m_edited.cbegin(); edited != m_edited.cend(); ++edited) settings.setValue(edited.key(), edited.value());
    settings.endGroup();
    QDialog::accept();
}

}  // namespace usdcc::usd
