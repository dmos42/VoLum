// Unit test for the XSETTINGS parser (IGraphicsLinuxXSettings.h): the wire format
// xsettingsd and mutter write, checked without a display. Exit 0 means every case
// parsed as expected; any mismatch prints the case and exits 1.
#include "IGraphicsLinuxXSettings.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{

void Put32(std::vector<uint8_t>& out, uint32_t v, bool littleEndian)
{
  if (littleEndian)
  {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
  }
  else
  {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
  }
}

// One blob in the XSETTINGS wire format, settings written in xsettingsd's byte order
// or its mirror (byte-order byte 0 = little endian, 1 = big endian).
struct Blob
{
  std::vector<uint8_t> bytes;
  bool littleEndian = true;
  int nSettings = 0;

  explicit Blob(bool le) : littleEndian(le)
  {
    bytes.push_back(le ? 0 : 1);
    bytes.push_back(0);
    bytes.push_back(0);
    bytes.push_back(0);
    Put32(bytes, 1, littleEndian); // serial
    Put32(bytes, 0, littleEndian); // n-settings, fixed up by Finish()
  }

  void AddString(const std::string& name, const std::string& value)
  {
    bytes.push_back(1); // string
    bytes.push_back(0);
    bytes.push_back(static_cast<uint8_t>(name.size() & 0xFF));
    bytes.push_back(static_cast<uint8_t>((name.size() >> 8) & 0xFF));
    bytes.insert(bytes.end(), name.begin(), name.end());
    for (size_t pad = XSettings::Padding4(name.size()); pad; --pad)
      bytes.push_back(0);
    Put32(bytes, 2, littleEndian); // change serial
    Put32(bytes, static_cast<uint32_t>(value.size()), littleEndian);
    bytes.insert(bytes.end(), value.begin(), value.end());
    for (size_t pad = XSettings::Padding4(value.size()); pad; --pad)
      bytes.push_back(0);
    nSettings++;
  }

  void AddInt(const std::string& name, int32_t value)
  {
    bytes.push_back(0); // integer
    bytes.push_back(0);
    bytes.push_back(static_cast<uint8_t>(name.size() & 0xFF));
    bytes.push_back(static_cast<uint8_t>((name.size() >> 8) & 0xFF));
    bytes.insert(bytes.end(), name.begin(), name.end());
    for (size_t pad = XSettings::Padding4(name.size()); pad; --pad)
      bytes.push_back(0);
    Put32(bytes, 3, littleEndian); // change serial
    Put32(bytes, static_cast<uint32_t>(value), littleEndian);
    nSettings++;
  }

  void Finish()
  {
    const uint32_t n = static_cast<uint32_t>(nSettings);
    if (littleEndian)
    {
      bytes[8] = static_cast<uint8_t>(n & 0xFF);
      bytes[9] = static_cast<uint8_t>((n >> 8) & 0xFF);
      bytes[10] = static_cast<uint8_t>((n >> 16) & 0xFF);
      bytes[11] = static_cast<uint8_t>((n >> 24) & 0xFF);
    }
    else
    {
      bytes[8] = static_cast<uint8_t>((n >> 24) & 0xFF);
      bytes[9] = static_cast<uint8_t>((n >> 16) & 0xFF);
      bytes[10] = static_cast<uint8_t>((n >> 8) & 0xFF);
      bytes[11] = static_cast<uint8_t>(n & 0xFF);
    }
  }
};

int gFailures = 0;

void Expect(int got, int want, const char* what)
{
  if (got == want)
  {
    printf("ok - %s (%d)\n", what, got);
    return;
  }

  printf("FAIL - %s : %d attendu, %d obtenu\n", what, want, got);
  gFailures++;
}

} // namespace

int main()
{
  {
    Blob blob(true);
    blob.AddString("Net/IconThemeName", "Adwaita");
    blob.AddString("Gdk/WindowScalingFactor", "1");
    blob.AddInt("Xft.dpi", 144);
    blob.Finish();
    Expect(XSettings::ParseXftDpi(blob.bytes.data(), blob.bytes.size()), 144,
           "Xft.dpi apres deux chaines (little endian)");
  }

  {
    // Names of every length 1..10 walk every padding 0..3; a wrong skip desyncs
    // the stream and the dpi read comes back wrong or 0.
    for (int nameLen = 1; nameLen <= 10; ++nameLen)
    {
      Blob blob(true);
      blob.AddString(std::string(nameLen, 'x'), "");
      blob.AddInt("Xft.dpi", 96);
      blob.Finish();
      Expect(XSettings::ParseXftDpi(blob.bytes.data(), blob.bytes.size()), 96, "nom de longueur quelconque");
    }
  }

  {
    Blob blob(false);
    blob.AddInt("Xft.dpi", 192);
    blob.Finish();
    Expect(XSettings::ParseXftDpi(blob.bytes.data(), blob.bytes.size()), 192, "Xft.dpi en grand boutien");
  }

  {
    Blob blob(true);
    blob.AddString("Net/ThemeName", "Breeze");
    blob.Finish();
    Expect(XSettings::ParseXftDpi(blob.bytes.data(), blob.bytes.size()), 0, "pas de Xft.dpi -> 0");
  }

  {
    Blob blob(true);
    blob.AddInt("Xft.dpi", 144);
    blob.Finish();
    Expect(XSettings::ParseXftDpi(blob.bytes.data(), blob.bytes.size() / 2), 0, "blob tronque -> 0");
    Expect(XSettings::ParseXftDpi(nullptr, 0), 0, "pointeur null -> 0");
  }

  {
    Blob blob(true);
    blob.AddInt("CursorSize", 24);
    blob.AddInt("Xft.dpi", 216);
    blob.AddString("Net/DndThreshold", "8");
    blob.Finish();
    Expect(XSettings::ParseXftDpi(blob.bytes.data(), blob.bytes.size()), 216,
           "Xft.dpi entre un int et une string");
  }

  if (gFailures)
  {
    printf("%d cas en echec\n", gFailures);
    return 1;
  }

  printf("tous les cas passent\n");
  return 0;
}
