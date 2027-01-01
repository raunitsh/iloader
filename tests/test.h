#pragma once

#include "rt/types.h"

// Records a failed check; the test keeps running so one run reports every failure.
void TestCheck (bool passed, const char * expression, const char * file, i32 line);

#define CHECK(cond) TestCheck ((cond), #cond, __FILE__, __LINE__)

// Every test is listed in the table in test_main.cpp.
void TestVecPushAndIndex ();
void TestVecMoveOnlyElements ();
void TestVecResizePopRemove ();
void TestVecPushAliasDuringGrow ();
void TestStrViewBasics ();
void TestStrViewSub ();
void TestStringAppendAndFormat ();
void TestStringMoveAndClone ();
void TestSortSmall ();
void TestSortLarge ();
void TestSortByKey ();
void TestResultOkAndFail ();
void TestLoopPipeReadable ();
void TestLoopOneShotTimer ();
void TestLoopRepeatingTimerCancel ();
void TestPlistParseBinaryFixture ();
void TestPlistParseXmlFixture ();
void TestPlistRoundTrip ();
void TestPlistEditing ();
void TestPlistRejectsMalformed ();
void TestBase64 ();
void TestHex ();
void TestIso8601 ();
void TestFileRoundTrip ();
void TestPathHelpers ();
void TestCrc32 ();
void TestDeflateRoundTrip ();
void TestInflateRejectsGarbage ();
void TestZipRoundTrip ();
void TestZipReadsPythonArchive ();
void TestDerEntitlements ();
void TestSignPackage ();
void TestSrpVectors ();
void TestSrpRejectsBadServer ();
void TestJson ();
void TestFontGlyphBounds ();
void TestKeymapParse ();
void TestKeymapFromCompositor ();
void TestCanvasClip ();
void TestGunzip ();
void TestIdentityWithAppleExtension ();
