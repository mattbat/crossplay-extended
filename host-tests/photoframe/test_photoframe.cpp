#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../../src/apps_custom/photoframe/PhotoFrameCore.h"

namespace {

void writeLE16(uint8_t* p, const uint16_t v) {
  p[0] = static_cast<uint8_t>(v & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void writeLE32(uint8_t* p, const uint32_t v) {
  p[0] = static_cast<uint8_t>(v & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
  p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void makeBmpHeader(uint8_t out[54], const int32_t w, const int32_t h, const uint16_t bpp, const uint32_t offBits,
                   const uint32_t totalSize) {
  std::memset(out, 0, 54);
  out[0] = 0x42;
  out[1] = 0x4D;
  writeLE32(out + 2, totalSize);
  writeLE32(out + 10, offBits);
  writeLE32(out + 14, 40);
  writeLE32(out + 18, static_cast<uint32_t>(w));
  writeLE32(out + 22, static_cast<uint32_t>(h));
  writeLE16(out + 26, 1);
  writeLE16(out + 28, bpp);
  writeLE32(out + 30, 0);
}

void testConfigRoundTrip() {
  photoframe::Config in;
  in.folder = "Family Trip";
  in.currentPhoto = "p0012.bmp";
  in.intervalSeconds = 1800;
  in.order = photoframe::Order::Shuffle;
  in.orientation = photoframe::Orientation::LandscapeCCW;
  in.sleepRotation = true;
  in.awakeSlideshow = true;
  in.shuffleSeed = 424242u;
  in.lastRotatedEpoch = 1780000123LL;

  const std::string encoded = photoframe::encodeConfig(in);
  photoframe::Config out;
  assert(photoframe::decodeConfig(encoded, out));
  assert(out.folder == in.folder);
  assert(out.currentPhoto == in.currentPhoto);
  assert(out.intervalSeconds == in.intervalSeconds);
  assert(out.order == in.order);
  assert(out.orientation == in.orientation);
  assert(out.sleepRotation == in.sleepRotation);
  assert(out.awakeSlideshow == in.awakeSlideshow);
  assert(out.shuffleSeed == in.shuffleSeed);
  assert(out.lastRotatedEpoch == in.lastRotatedEpoch);

  // Path traversal values in config must be dropped safely.
  photoframe::Config hostile;
  assert(photoframe::decodeConfig("folder=../secret\ncurrent=../../etc\ninterval=300\n", hostile));
  assert(hostile.folder.empty());
  assert(hostile.currentPhoto.empty());
  assert(hostile.intervalSeconds == 300);
}

void testFolderAndFileHygiene() {
  assert(photoframe::isValidFolderName("Family"));
  assert(photoframe::isValidFolderName("Summer 2026"));
  assert(!photoframe::isValidFolderName(""));
  assert(!photoframe::isValidFolderName(".hidden"));
  assert(!photoframe::isValidFolderName(".."));
  assert(!photoframe::isValidFolderName("a/b"));
  assert(!photoframe::isValidFolderName("a\\b"));
  assert(!photoframe::isValidFolderName(" leading"));

  assert(photoframe::sanitizeFolderName("  Vacations!! 2026  ") == "Vacations 2026");
  assert(photoframe::sanitizeFolderName("../../etc") == "etc");
  assert(photoframe::sanitizeFolderName("///...") == "");

  assert(photoframe::isBmpFile("p0001.bmp"));
  assert(photoframe::isBmpFile("IMG.BMP"));
  assert(!photoframe::isBmpFile("p0001.bmp.part"));
  assert(!photoframe::isBmpFile(".hidden.bmp"));
  assert(photoframe::isPhotoFile("photo.jpg"));
  assert(photoframe::isPhotoFile("photo.JPEG"));
  assert(photoframe::isPhotoFile("photo.png"));
  assert(!photoframe::isPhotoFile("notes.txt"));
  assert(!photoframe::isPhotoFile("p0001.bmp.part"));

  assert(photoframe::displayName("summer_beach-01.bmp") == "summer beach 01");
  assert(photoframe::folderPath("") == "/photos");
  assert(photoframe::folderPath("Family") == "/photos/Family");
  assert(photoframe::photoPath("Family", "p0001.bmp") == "/photos/Family/p0001.bmp");
  assert(photoframe::photoPath("Family", "../bad.bmp").empty());
}

void testBmpValidation() {
  uint8_t hdr[54];

  // Valid 480x800 2bpp 4-level grayscale BMP (96,070 bytes)
  makeBmpHeader(hdr, 480, 800, 2, 70, 96070);
  auto info = photoframe::inspectBmpHeader(hdr, sizeof(hdr), 96070);
  assert(info.valid);
  assert(info.width == 480 && info.height == 800 && info.bpp == 2);

  // Truncated upload rejected
  assert(!photoframe::inspectBmpHeader(hdr, sizeof(hdr), 50000).valid);

  // Valid 480x800 1bpp B&W BMP (48,062 bytes)
  makeBmpHeader(hdr, 480, 800, 1, 62, 48062);
  info = photoframe::inspectBmpHeader(hdr, sizeof(hdr), 48062);
  assert(info.valid);
  assert(info.bpp == 1);

  // Bad magic rejected
  hdr[0] = 'X';
  assert(!photoframe::inspectBmpHeader(hdr, sizeof(hdr), 48062).valid);

  // Oversized file rejected
  makeBmpHeader(hdr, 480, 800, 2, 70, photoframe::kMaxUploadBytes + 1);
  assert(!photoframe::inspectBmpHeader(hdr, sizeof(hdr), photoframe::kMaxUploadBytes + 1).valid);
}

void testUploadNamingAndOrdering() {
  std::vector<std::string> names = {"p0001.bmp", "P0002.BMP", "p0004.bmp"};
  assert(photoframe::nextUploadName(names) == "p0003.bmp");

  uint32_t seed = 1;
  assert(photoframe::pickNextIndex(3, 0, photoframe::Order::Sequential, seed) == 1);
  assert(photoframe::pickNextIndex(3, 2, photoframe::Order::Sequential, seed) == 0);
  assert(photoframe::pickPrevIndex(3, 0) == 2);
  assert(photoframe::pickPrevIndex(3, 2) == 1);

  // Shuffle must never repeat the immediate current photo when count > 1.
  int cur = 0;
  for (int i = 0; i < 500; ++i) {
    const int nxt = photoframe::pickNextIndex(5, cur, photoframe::Order::Shuffle, seed);
    assert(nxt >= 0 && nxt < 5);
    assert(nxt != cur);
    cur = nxt;
  }
}

void testSleepScheduleDecisions() {
  photoframe::Config cfg;
  cfg.sleepRotation = false;
  cfg.intervalSeconds = 3600;
  auto d = photoframe::decideSleepWake(cfg, 1800000000LL, false);
  assert(!d.rotateNow && d.nextWakeSeconds == 0);

  cfg.sleepRotation = true;
  // Timer wake always rotates and re-arms.
  d = photoframe::decideSleepWake(cfg, 1800000000LL, true);
  assert(d.rotateNow && d.nextWakeSeconds == 3600);

  // Attended sleep mid-interval arms only the remaining seconds.
  cfg.lastRotatedEpoch = 1800000000LL;
  d = photoframe::decideSleepWake(cfg, 1800001000LL, false);
  assert(!d.rotateNow && d.nextWakeSeconds == 2600);

  // Attended sleep past due rotates immediately and arms full interval.
  d = photoframe::decideSleepWake(cfg, 1800004000LL, false);
  assert(d.rotateNow && d.nextWakeSeconds == 3600);

  // No trusted clock: keep current photo on attended sleep, arm full interval.
  d = photoframe::decideSleepWake(cfg, 0, false);
  assert(!d.rotateNow && d.nextWakeSeconds == 3600);

  // Combine wake timers picks earliest nonzero.
  assert(photoframe::combineWakeSeconds(0, 0) == 0);
  assert(photoframe::combineWakeSeconds(0, 900) == 900);
  assert(photoframe::combineWakeSeconds(3600, 0) == 3600);
  assert(photoframe::combineWakeSeconds(3600, 900) == 900);
  assert(photoframe::combineWakeSeconds(300, 1800) == 300);
}

}  // namespace

int main() {
  testConfigRoundTrip();
  testFolderAndFileHygiene();
  testBmpValidation();
  testUploadNamingAndOrdering();
  testSleepScheduleDecisions();
  std::printf("photoframe host tests: ALL PASSED\n");
  return 0;
}
