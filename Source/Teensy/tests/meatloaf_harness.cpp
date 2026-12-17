// SPDX-License-Identifier: MIT
// meatloaf_harness: MountDxxFile() (MeatloafComm.ino) against a fake Meatloaf console behind
// USBHostSerial, modeled on Meatloaf's lib/console/Commands/XFERCommands.cpp. Setup from stdin,
// one command a line, then "run":
//   file N         the selected file holds N bytes (i * 7 + 3, as bytes)
//   silent         the board never answers
//   openerror      rx answers "2 Error: Can't open file!" before reading its header
//   stall N        no acks for bytes past the Nth
//   delay N MS     acks for bytes past the Nth are held MS ms (an SD write)
//   lose N         the line drops bytes past the Nth; the board gives up 2 s after the last
//   badcrc         rx answers a checksum mismatch
//   dev8off        "iec" lists device 8 as inactive
//   clear          the board behaves again (clears silent, openerror, stall, delay, badcrc, dev8off)
//   wait MS        MS ms pass
//   run            calls MountDxxFile()
// Output: "msg <text>" per message to the C64, "cmd <line>" per command line the board
// reads, "header <line>", "data <crc32 %08x> <count>", "stray <line>" for a line arriving
// between an rx and the next command, "shell N" (bytes the shell took after an rx error),
// "maxinflight N", "elapsed MS", "scratch N".
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iostream>
#include <string>
#include <vector>

#define FLASHMEM
#define PSTR(s) (s)
#define Printf_dbg(...) ((void)sizeof(std::printf(__VA_ARGS__)))
#define MaxPathLength 300
#define FILE_READ 0
#define USBHOST_SERIAL_8N1 0

static uint32_t Now = 1000;
static uint32_t millis() { return Now; }

static void SendMsgPrintfln(const char *Fmt, ...)
{
   char Buf[512];
   va_list ap;
   va_start(ap, Fmt);
   vsnprintf(Buf, sizeof Buf, Fmt, ap);
   va_end(ap);
   std::string s(Buf);
   for (char &c : s) if (c == '\r' || c == '\n') c = ' ';
   std::printf("msg %s\n", s.c_str());
}

static uint32_t Crc32(const uint8_t *p, size_t n, uint32_t c = 0)
{
   c = ~c;
   while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & -(c & 1)); }
   return ~c;
}

class CRC32
{
public:
   void update(uint8_t b) { c_ = Crc32(&b, 1, c_); }
   uint32_t finalize() { return c_; }
private:
   uint32_t c_ = 0;
};

static std::vector<uint8_t> FileBytes;

class File
{
public:
   File() {}
   explicit File(bool open) : open_(open) {}
   explicit operator bool() const { return open_; }
   uint32_t size() { return FileBytes.size(); }
   int read(uint8_t *buf, size_t n)
   {
      size_t k = FileBytes.size() - pos_ < n ? FileBytes.size() - pos_ : n;
      std::memcpy(buf, FileBytes.data() + pos_, k);
      pos_ += k;
      return (int)k;
   }
   bool seek(uint32_t p) { pos_ = p; return true; }
   void close() { open_ = false; }
private:
   bool open_ = false;
   size_t pos_ = 0;
};

struct FS { File open(const char *, int) { return File(true); } } FakeFS;

// ---- the fake Meatloaf console ----
static bool Silent, OpenError, BadCrc, Dev8Off;
static long StallAfter = -1, DelayAfter = -1, DelayMs = 0, LoseAfter = -1;

struct OutByte { char c; uint32_t at; };
static std::deque<OutByte> Out;
enum BoardState { Line, RxHeader, RxData, Drain };
static BoardState State = Line;
static std::string LineBuf;
static bool AfterRx;
static long RxSize, RxCount, AcksRead, MaxInflight, ShellBytes;
static uint32_t RxCrc, HoldUntil, DrainQuietFrom, LastInAt;

static void Say(const std::string &s, uint32_t at = 0)
{
   if (Silent) return;
   for (char c : s) Out.push_back({c, at});
}

// DrainOnError: after a failed rx the board discards input until it has been quiet for 100 ms,
// then the shell prints its prompt.
static void RxFailed(const char *Msg, uint32_t At)
{
   Say(Msg, At);
   State = Drain;
   DrainQuietFrom = At > Now ? At : Now;
}

static void BoardTick()
{
   const uint32_t ReadingFrom = LastInAt > HoldUntil ? LastInAt : HoldUntil;
   const bool Stalled = StallAfter >= 0 && RxCount > StallAfter;
   if ((State == RxHeader || State == RxData) && !Stalled && Now >= ReadingFrom + 2000)
   {
      char Msg[64];
      std::snprintf(Msg, sizeof Msg, "3 Error: Receive Timeout at %ld bytes\r\n", RxCount);
      RxFailed(Msg, Now);
   }
   if (State == Drain && Now >= DrainQuietFrom + 100)
   {
      Say("]# ", Now);
      State = Line;
      AfterRx = false;
   }
}

static void RxDone()
{
   std::printf("data %08x %ld\n", RxCrc, RxCount);
   AfterRx = true;
   if (BadCrc) { RxFailed("2 Error: Checksum mismatch! src[x] != dest[y]\r\n", HoldUntil); return; }
   Say("0 OK\r\n]# ", HoldUntil);
   State = Line;
}

static long LineBytes;

static void BoardTakes(uint8_t b)
{
   if (State == RxData && LoseAfter >= 0 && ++LineBytes > LoseAfter) return;
   LastInAt = Now;
   switch (State)
   {
   case Drain:
      ShellBytes++;
      if (Now > DrainQuietFrom) DrainQuietFrom = Now;
      return;
   case RxHeader:
      if (b != '\n') { LineBuf += (char)b; return; }
      std::printf("header %s\n", LineBuf.c_str());
      RxSize = std::atol(LineBuf.c_str());
      LineBuf.clear();
      RxCount = 0; RxCrc = 0; AcksRead = 0; LineBytes = 0;
      if (RxSize == 0) RxDone(); else State = RxData;
      return;
   case RxData:
   {
      RxCount++;
      RxCrc = Crc32(&b, 1, RxCrc);
      long inflight = RxCount - AcksRead * 64;
      if (inflight > MaxInflight) MaxInflight = inflight;
      if (DelayAfter >= 0 && RxCount == DelayAfter + 1) HoldUntil = Now + DelayMs;
      bool stalled = StallAfter >= 0 && RxCount > StallAfter;
      if (!stalled && (RxCount % 64 == 0 || RxCount == RxSize)) Say("+", HoldUntil);
      if (RxCount == RxSize && !stalled) RxDone();
      return;
   }
   case Line:
      if (b != '\n') { LineBuf += (char)b; return; }
      std::string l = LineBuf;
      LineBuf.clear();
      if (!l.empty() && l.back() == '\r') l.pop_back();
      if (Silent) return;
      std::printf("cmd %s\n", l.c_str());
      if (AfterRx && l.rfind("mount ", 0) != 0) std::printf("stray %s\n", l.c_str());
      AfterRx = false;
      Say(l + "\r\n");
      if (l.rfind("rx ", 0) == 0)
      {
         if (OpenError) RxFailed("2 Error: Can't open file!\r\n", Now);
         else State = RxHeader;
         return;
      }
      if (l == "iec")
      {
         // Meatloaf's iec command (IECCommands.cpp); a debug line first, as the console often has one
         Say("\x1b[0;33m[lib/device/iec/iec.cpp:1] scan(): x\x1b[0m\r\n");
         Say("IEC bus: enabled\r\nAttached devices:\r\n #4 : printer   active\r\n");
         Say(Dev8Off ? " #8 : drive     inactive\r\n" : " #8 : drive     active\r\n");
         Say(" #9 : drive     inactive\r\n #10: drive     inactive\r\n #30: meatloaf  active\r\n");
      }
      Say("]# ");
      return;
   }
}

struct FakeUSBHostSerial
{
   void begin(uint32_t, int) {}
   int available()
   {
      BoardTick();
      int n = 0;
      for (auto &o : Out) { if (o.at > Now) break; n++; }
      if (n == 0) Now++;
      return n;
   }
   int read()
   {
      if (Out.empty() || Out.front().at > Now) return -1;
      char c = Out.front().c;
      Out.pop_front();
      if (c == '+') AcksRead++;
      return (uint8_t)c;
   }
   size_t write(uint8_t b) { BoardTakes(b); return 1; }
   size_t write(const uint8_t *p, size_t n) { for (size_t i = 0; i < n; i++) BoardTakes(p[i]); return n; }
   size_t print(char c) { return write((uint8_t)c); }
   size_t print(const char *s) { return write((const uint8_t *)s, std::strlen(s)); }
   int printf(const char *Fmt, ...)
   {
      char Buf[512];
      va_list ap;
      va_start(ap, Fmt);
      int n = vsnprintf(Buf, sizeof Buf, Fmt, ap);
      va_end(ap);
      write((const uint8_t *)Buf, std::strlen(Buf));
      return n;
   }
} USBHostSerial;

// ---- what MountDxxFile() reads from the rest of the firmware ----
struct StructMenuItem { unsigned char ItemType; uint8_t IOHndlrAssoc; char *Name; uint8_t *Code_Image; uint32_t Size; };
enum { rtD64 = 20, rtD71, rtD81 };
enum { rwRegScratch = 1, rwRegCursorItemOnPg = 2 };
typedef int RegMenuTypes;
static uint8_t IO1[256];
static uint16_t SelItemFullIdx;
static char ItemName[] = "test.d64";
static StructMenuItem Items[1] = {{rtD64, 0, ItemName, nullptr, 0}};
static StructMenuItem *MenuSource = Items;
static uint16_t MenuIdxFromRegs(uint8_t) { return 0; }
static bool GetCurrentFilePathName(char *p, size_t n) { std::snprintf(p, n, "/SD:/test.d64"); return true; }
static RegMenuTypes RegMenuTypeFromFileName(char **) { return 0; }
static FS *FSfromSourceID(RegMenuTypes) { return &FakeFS; }

#include "MeatloafComm.ino"

int main()
{
   std::string cmd;
   while (std::cin >> cmd)
   {
      if (cmd == "file") { long n; std::cin >> n; FileBytes.resize(n); for (long i = 0; i < n; i++) FileBytes[i] = (uint8_t)(i * 7 + 3); }
      else if (cmd == "silent") Silent = true;
      else if (cmd == "openerror") OpenError = true;
      else if (cmd == "stall") std::cin >> StallAfter;
      else if (cmd == "delay") std::cin >> DelayAfter >> DelayMs;
      else if (cmd == "badcrc") BadCrc = true;
      else if (cmd == "dev8off") Dev8Off = true;
      else if (cmd == "lose") std::cin >> LoseAfter;
      else if (cmd == "clear") { Silent = OpenError = BadCrc = Dev8Off = false; StallAfter = DelayAfter = LoseAfter = -1; }
      else if (cmd == "wait") { long ms; std::cin >> ms; Now += ms; BoardTick(); }
      else if (cmd == "run")
      {
         uint32_t start = Now;
         MountDxxFile();
         std::printf("shell %ld\nmaxinflight %ld\nelapsed %u\nscratch %d\n",
                     ShellBytes, MaxInflight, (unsigned)(Now - start), IO1[rwRegScratch]);
      }
      else { std::fprintf(stderr, "unknown %s\n", cmd.c_str()); return 1; }
   }
   return 0;
}
