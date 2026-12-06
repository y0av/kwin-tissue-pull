#include "settings.h"

#include <KCModule>
#include <KConfigGroup>
#include <KPluginFactory>
#include <KSharedConfig>

#include <QComboBox>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QSlider>
#include <QTabWidget>
#include <QVBoxLayout>

#include <cmath>
#include <vector>

using namespace tissuepull;

class TissuePullEffectConfig : public KCModule
{
    Q_OBJECT

public:
    TissuePullEffectConfig(QObject *parent, const KPluginMetaData &data);

    void load() override;
    void save() override;
    void defaults() override;

private:
    struct Row
    {
        const Setting *setting;
        QSlider *slider;
        QLabel *value;
    };

    static int position(const Setting &s, double value);
    static double valueAt(const Setting &s, int position);
    double value(const char *key) const;
    QString format(const Row &row) const;
    void setValues(const std::vector<double> &values);
    void changed();

    std::vector<Row> m_rows;
    std::vector<double> m_saved;
    QComboBox *m_preset = nullptr;
    bool m_updating = false;
};

K_PLUGIN_CLASS(TissuePullEffectConfig)

TissuePullEffectConfig::TissuePullEffectConfig(QObject *parent, const KPluginMetaData &data)
    : KCModule(parent, data)
{
    auto *layout = new QVBoxLayout(widget());

    auto *presetRow = new QHBoxLayout;
    presetRow->addWidget(new QLabel(QStringLiteral("Preset:")));
    m_preset = new QComboBox;
    for (const Preset &preset : presets) {
        m_preset->addItem(QString::fromUtf8(preset.name));
    }
    m_preset->addItem(QStringLiteral("Custom"));
    presetRow->addWidget(m_preset);
    presetRow->addStretch();
    layout->addLayout(presetRow);

    auto *tabs = new QTabWidget;
    layout->addWidget(tabs);
    QGridLayout *grid = nullptr;
    QString group;
    int r = 0;
    for (const Setting &s : settings) {
        if (group != QString::fromUtf8(s.group)) {
            group = QString::fromUtf8(s.group);
            auto *page = new QWidget;
            auto *pageLayout = new QVBoxLayout(page);
            grid = new QGridLayout;
            grid->setColumnStretch(1, 1);
            pageLayout->addLayout(grid);
            pageLayout->addStretch();
            tabs->addTab(page, group);
            r = 0;
        }
        auto *label = new QLabel(QString::fromUtf8(s.label));
        auto *slider = new QSlider(Qt::Horizontal);
        slider->setRange(0, position(s, s.max));
        slider->setMinimumWidth(240);
        auto *value = new QLabel;
        value->setMinimumWidth(70);
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        if (s.tip) {
            label->setToolTip(QString::fromUtf8(s.tip));
            slider->setToolTip(QString::fromUtf8(s.tip));
        }
        grid->addWidget(label, r, 0);
        grid->addWidget(slider, r, 1);
        grid->addWidget(value, r, 2);
        r++;
        m_rows.push_back({&s, slider, value});
        connect(slider, &QSlider::valueChanged, this, &TissuePullEffectConfig::changed);
    }

    connect(m_preset, &QComboBox::activated, this, [this](int index) {
        if (index >= int(std::size(presets))) {
            return;
        }
        std::vector<double> values;
        for (const Row &row : m_rows) {
            values.push_back(presetValue(presets[index], *row.setting));
        }
        setValues(values);
    });
}

int TissuePullEffectConfig::position(const Setting &s, double value)
{
    return int(std::lround((clampSetting(s, value) - s.min) / s.step));
}

double TissuePullEffectConfig::valueAt(const Setting &s, int position)
{
    const double v = s.min + position * s.step;
    return std::round(v / s.step) * s.step;
}

double TissuePullEffectConfig::value(const char *key) const
{
    for (const Row &row : m_rows) {
        if (std::string_view(row.setting->key) == key) {
            return valueAt(*row.setting, row.slider->value());
        }
    }
    return 0;
}

QString TissuePullEffectConfig::format(const Row &row) const
{
    const Setting &s = *row.setting;
    const double v = valueAt(s, row.slider->value());
    const int decimals = s.step >= 1 ? 0 : s.step >= 0.1 ? 1 : 2;
    switch (s.format) {
    case Format::Milliseconds:
        return QStringLiteral("%1 ms").arg(std::lround(v));
    case Format::RestoreMilliseconds:
        return QStringLiteral("%1 ms").arg(std::lround(v * value("Duration")));
    case Format::Pixels:
        return QStringLiteral("%1 px").arg(std::lround(v));
    case Format::Percent:
        return QStringLiteral("%1%").arg(std::lround(v * 100));
    case Format::Multiplier:
        return QStringLiteral("%1×").arg(v, 0, 'f', decimals);
    case Format::PlusPercent:
        return QStringLiteral("+%1%").arg((v - 1) * 100, 0, 'f', 1);
    case Format::Number:
        break;
    }
    return QString::number(v, 'f', decimals);
}

void TissuePullEffectConfig::setValues(const std::vector<double> &values)
{
    m_updating = true;
    for (size_t i = 0; i < m_rows.size(); i++) {
        m_rows[i].slider->setValue(position(*m_rows[i].setting, values[i]));
    }
    m_updating = false;
    changed();
}

void TissuePullEffectConfig::changed()
{
    if (m_updating) {
        return;
    }
    bool isDefault = true;
    bool isSaved = m_saved.size() == m_rows.size();
    int preset = int(std::size(presets));
    std::vector<bool> matches(std::size(presets), true);
    for (size_t i = 0; i < m_rows.size(); i++) {
        const Row &row = m_rows[i];
        const Setting &s = *row.setting;
        row.value->setText(format(row));
        const int pos = row.slider->value();
        isDefault = isDefault && pos == position(s, s.defaultValue);
        isSaved = isSaved && pos == position(s, m_saved[i]);
        for (size_t p = 0; p < std::size(presets); p++) {
            matches[p] = matches[p] && pos == position(s, presetValue(presets[p], s));
        }
    }
    for (size_t p = 0; p < std::size(presets); p++) {
        if (matches[p]) {
            preset = int(p);
            break;
        }
    }
    m_preset->setCurrentIndex(preset);
    setNeedsSave(!isSaved);
    setRepresentsDefaults(isDefault);
}

void TissuePullEffectConfig::load()
{
    KCModule::load();
    const KConfigGroup cg = KSharedConfig::openConfig(QStringLiteral("kwinrc"))->group(QStringLiteral("Effect-tissuepull"));
    m_saved.clear();
    for (const Row &row : m_rows) {
        m_saved.push_back(cg.readEntry(row.setting->key, row.setting->defaultValue));
    }
    setValues(m_saved);
}

void TissuePullEffectConfig::save()
{
    KCModule::save();
    KSharedConfigPtr config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    KConfigGroup cg = config->group(QStringLiteral("Effect-tissuepull"));
    m_saved.clear();
    for (const Row &row : m_rows) {
        const Setting &s = *row.setting;
        const double v = valueAt(s, row.slider->value());
        m_saved.push_back(v);
        if (row.slider->value() == position(s, s.defaultValue)) {
            cg.deleteEntry(s.key);
        } else {
            cg.writeEntry(s.key, QString::number(v, 'g', 6));
        }
    }
    config->sync();
    QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.KWin"),
                                                          QStringLiteral("/Effects"),
                                                          QStringLiteral("org.kde.kwin.Effects"),
                                                          QStringLiteral("reconfigureEffect"));
    message << QStringLiteral("tissuepull");
    QDBusConnection::sessionBus().send(message);
    changed();
}

void TissuePullEffectConfig::defaults()
{
    KCModule::defaults();
    std::vector<double> values;
    for (const Row &row : m_rows) {
        values.push_back(row.setting->defaultValue);
    }
    setValues(values);
}

#include "tissuepull_config.moc"
