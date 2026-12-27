#pragma once

namespace score
{
class HeaderTabs;

//! Screen readers see the tabs of the documents as a list of tabs
void makeAccessible(HeaderTabs& tabs);
//! They are told of the tabs that were added, removed, renamed or shown
void tellAccessibility(HeaderTabs& tabs);
}
