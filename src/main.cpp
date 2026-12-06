#include "tissuepull.h"

namespace KWin
{

KWIN_EFFECT_FACTORY_SUPPORTED(TissuePullEffect,
                              "metadata.json",
                              return TissuePullEffect::supported();)

} // namespace KWin

#include "main.moc"
