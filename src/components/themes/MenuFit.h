#pragma once

// Vertical button-menu layout: each theme's row height and gap, with the rows
// shrunk evenly (never below minRowHeight) when `count` of them would not fit
// in the available height. Pure arithmetic so the host suite can pin it. A
// theme's menuRows() and HomeActivity's touch grid both come from here, so the
// drawn rows and the tap bands always agree.
namespace menufit {

struct Rows {
  int top;        // y of the first row
  int rowHeight;  // drawn height of each row
  int pitch;      // distance between row tops: rowHeight + gap
};

constexpr Rows fit(const int top, const int availableHeight, const int count, const int rowHeight, const int gap,
                   const int minRowHeight) {
  if (count <= 0 || count * rowHeight + (count - 1) * gap <= availableHeight) {
    return Rows{top, rowHeight, rowHeight + gap};
  }
  int shrunk = (availableHeight - (count - 1) * gap) / count;
  if (shrunk < minRowHeight) shrunk = minRowHeight;
  if (shrunk > rowHeight) shrunk = rowHeight;
  return Rows{top, shrunk, shrunk + gap};
}

}  // namespace menufit
