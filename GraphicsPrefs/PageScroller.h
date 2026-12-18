/*
 * Copyright 2026, Quasar contributors. MIT licence.
 */
#pragma once

#include <View.h>

class BScrollBar;


/*!	A tab page that scrolls vertically when it is taller than the screen
	allows. At a large system font the Graphics window grew taller than
	the screen (a 20-point font: 1039x1052 on a 1280x800 screen) and its
	lower part could not be reached. This view asks the layout for at most
	the screen's height (less room for the title and tab bars), lays the
	page out at its own full height inside, and shows a vertical scroll
	bar only while the page does not fit. It takes the page's name, which
	the tab view shows as the tab's label.
*/
class PageScroller : public BView {
public:
	explicit PageScroller(BView *page);

	BView *Page() const {return fPage;}

	BSize MinSize() override;
	BSize PreferredSize() override;
	BSize MaxSize() override;

protected:
	void DoLayout() override;

private:
	float HeightLimit();
	float PageHeight(float width);

	BView *fPage;
	BView *fClip;
	BScrollBar *fBar;
};
