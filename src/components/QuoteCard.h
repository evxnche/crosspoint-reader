#pragma once

#include "components/themes/BaseTheme.h"

class GfxRenderer;
struct Quote;

// One quote set as large as it fits, with its source under a short rule.
namespace QuoteCard {

// Returns the y of the rule, where the source begins.
int draw(const GfxRenderer& renderer, const Quote& quote, const Rect& area);

// Paints the next highlight as a full-screen sleep image. False when there is
// nothing to show, with the screen left as it was.
bool drawSleepScreen(GfxRenderer& renderer);

}  // namespace QuoteCard
