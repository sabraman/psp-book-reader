#pragma once

// Pure line reconstruction with emphasis segments. Extracted from
// processLayout (src/core/main.cpp) so the host tests can pin the
// offset arithmetic: main.cpp needs PSP headers and cannot be
// compiled on a host, but this header can. processLayout owns word
// measurement; this owns joining words into the line text and
// slicing it into emphasis segments.
//
// Segment model: a boundary sits before the separating space, so
// the space belongs to the following segment (matching how layout
// measures that space with the following word's flags). Segments
// tile [0, lineLen) contiguously. At most maxSegs-1 boundaries are
// created; flag runs beyond that merge into the last segment and
// render with its flags. Words that do not fit the line cap are
// omitted from the text (and from segment widths), mirroring the
// pre-existing line reconstruction truncation.
//
// SegT is main.cpp's LineSegment in production and a mirror struct
// in the host tests; both carry start/len/flags/width fields.
// spaceWidthsByFlag is the flat [style][flags&3] cached space-width
// table (may be nullptr, as may wordFlags/wordWidths/spaceWidths
// inputs individually in tests).

#include "text_renderer.h"

#include <cstring>

template <typename SegT>
int BuildLineSegments(const char *const *words, const int *wordLens,
                      const TextStyle *wordStyles,
                      const unsigned char *wordFlags,
                      const int *wordWidths,
                      const int *spaceWidthsByFlag, int startIdx,
                      int endIdx, char *lineText, int lineCap,
                      SegT *segs, int maxSegs, int *outLen) {
  int lineLen = 0;
  int segCount = 0;
  if (endIdx <= startIdx) {
    lineText[0] = '\0';
    *outLen = 0;
    return 0;
  }
  int segStart = 0;
  int segWidth = 0;
  unsigned char segFlag = wordFlags ? wordFlags[startIdx] : 0;
  for (int i = startIdx; i < endIdx; i++) {
    int wlen = wordLens[i];
    if (lineLen + wlen + 2 < lineCap) {
      if (i > startIdx) {
        if (wordFlags && wordFlags[i] != segFlag &&
            segCount < maxSegs - 1) {
          segs[segCount].start = segStart;
          segs[segCount].len = lineLen - segStart;
          segs[segCount].flags = segFlag;
          segs[segCount].width = segWidth;
          segCount++;
          segStart = lineLen;
          segFlag = wordFlags[i];
          segWidth = 0;
        }
        lineText[lineLen++] = ' ';
        if (spaceWidthsByFlag && wordStyles) {
          int fl = wordFlags ? (wordFlags[i] & 3) : 0;
          segWidth += spaceWidthsByFlag[(int)wordStyles[i] * 4 + fl];
        }
      }
      if (words && words[i]) {
        memcpy(lineText + lineLen, words[i], wlen);
        lineLen += wlen;
      }
      if (wordWidths)
        segWidth += wordWidths[i];
    }
  }
  lineText[lineLen] = '\0';
  segs[segCount].start = segStart;
  segs[segCount].len = lineLen - segStart;
  segs[segCount].flags = segFlag;
  segs[segCount].width = segWidth;
  segCount++;
  *outLen = lineLen;
  return segCount;
}
