/*
 * Copyright 2026, Quasar contributors. MIT licence.
 */
#include "PageScroller.h"

#include <ControlLook.h>
#include <LayoutUtils.h>
#include <Screen.h>
#include <ScrollBar.h>
#include <Window.h>

#include <math.h>

#include <algorithm>


// Room the window needs above and below a page: its title bar, the tab
// bar, the insets and the border, in multiples of the plain font's height,
// so the limit scales with the font as they do.
static const float kRoomInLines = 6;


PageScroller::PageScroller(BView *page)
	:
	BView(page->Name(), B_FRAME_EVENTS),
	fPage(page)
{
	SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	fClip = new BView("clip", 0);
	fClip->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	AddChild(fClip);
	fClip->AddChild(fPage);
	fBar = new BScrollBar("scroll", fClip, 0, 0, B_VERTICAL);
	AddChild(fBar);
	fBar->Hide();
}


float
PageScroller::HeightLimit()
{
	BScreen screen(Window());
	font_height fh;
	be_plain_font->GetHeight(&fh);
	float line = ceilf(fh.ascent + fh.descent + fh.leading);
	return std::max(100.0f, screen.Frame().Height() - kRoomInLines * line);
}


// The page's height at a width: more than its minimum when it has text
// that wraps (the notes on the Settings page).
float
PageScroller::PageHeight(float width)
{
	float height = fPage->MinSize().height;
	if (fPage->HasHeightForWidth()) {
		float min, max, preferred;
		fPage->GetHeightForWidth(width, &min, &max, &preferred);
		height = std::max(height, min);
	}
	return height;
}


BSize
PageScroller::MinSize()
{
	BSize page = fPage->MinSize();
	page.height = PageHeight(fPage->PreferredSize().width);
	float bar = be_control_look->GetScrollBarWidth(B_VERTICAL);
	float height = std::min(page.height, HeightLimit());
	// The scroll bar is shown when the page is cut: room for it then.
	float width = page.width + (height < page.height ? bar : 0);
	return BLayoutUtils::ComposeSize(ExplicitMinSize(), BSize(width, height));
}


BSize
PageScroller::PreferredSize()
{
	BSize page = fPage->PreferredSize();
	BSize min = MinSize();
	page.width = std::max(page.width, min.width);
	page.height = std::max(page.height, PageHeight(page.width));
	page.height = std::max(min.height, std::min(page.height, HeightLimit()));
	return BLayoutUtils::ComposeSize(ExplicitPreferredSize(), page);
}


BSize
PageScroller::MaxSize()
{
	return BLayoutUtils::ComposeSize(ExplicitMaxSize(),
		BSize(B_SIZE_UNLIMITED, B_SIZE_UNLIMITED));
}


void
PageScroller::DoLayout()
{
	BRect bounds = Bounds();
	float bar = be_control_look->GetScrollBarWidth(B_VERTICAL);
	float pageHeight = PageHeight(bounds.Width());
	bool scroll = pageHeight > bounds.Height() + 0.5f;
	if (scroll)		// narrower with the scroll bar: wrapped text is taller
		pageHeight = PageHeight(bounds.Width() - bar);

	float clipWidth = bounds.Width() - (scroll ? bar : 0);
	fClip->MoveTo(0, 0);
	fClip->ResizeTo(clipWidth, bounds.Height());
	if (scroll) {
		fBar->MoveTo(clipWidth + 1, 0);
		fBar->ResizeTo(bar - 1, bounds.Height());
		if (fBar->IsHidden(this))
			fBar->Show();
	} else if (!fBar->IsHidden(this)) {
		fBar->Hide();
	}

	float height = std::max(pageHeight, bounds.Height());
	fPage->MoveTo(0, 0);
	fPage->ResizeTo(clipWidth, height);
	if (fPage->GetLayout() != nullptr)
		fPage->Layout(false);

	float range = std::max(0.0f, height - bounds.Height());
	fBar->SetRange(0, range);
	fBar->SetProportion(range > 0 ? bounds.Height() / height : 1);
	fBar->SetSteps(be_plain_font->Size() * 2, bounds.Height() * 0.9f);
	if (!scroll)
		fClip->ScrollTo(0, 0);
}
