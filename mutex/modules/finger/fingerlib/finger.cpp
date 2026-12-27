#include "finger.hpp"

#include <stdio.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>

#include "acknowledgement.hpp"
#include "verification.hpp"

namespace {

constexpr char kFingerNumberPath[] = HOME_PREFIX "fingerNum.txt";
constexpr u16 kLastPage = 99;
u32 AS608Addr = 0xffffffff;
fingerEventInterFace *fingerEventInterFace_ = nullptr;

// The AS608 protocol has no request ID. Serialize commands and keep the
// receiver from editing a reply after the waiting caller has claimed it.
std::mutex commandMutex;
std::mutex replyMutex;
std::condition_variable replyReady;
fingerprint::Acknowledgement reply;
bool awaitingReply = false;

void beginReply() {
  std::lock_guard<std::mutex> lock(replyMutex);
  reply.reset();
  awaitingReply = true;
}

const u8 *JudgeStr(u16 waittime, std::size_t resultSize = 0) {
  std::unique_lock<std::mutex> lock(replyMutex);
  const bool ready = replyReady.wait_for(lock, std::chrono::milliseconds(waittime),
                                         [] { return reply.ready(); });
  awaitingReply = false;
  return ready ? reply.validate(AS608Addr, resultSize) : nullptr;
}

void promptForFinger() {
  if (std::system("aplay " HOME_PREFIX "audio/10.wav") != 0) {
    std::cerr << "Failed to play fingerprint prompt\n";
  }
}

void waitForNextScan() { usleep(500 * 1000); }

bool saveFingerNumber(u8 number) {
  std::ofstream file(kFingerNumberPath, std::ios::binary);
  file.write(reinterpret_cast<const char *>(&number), sizeof(number));
  file.close();
  if (file) return true;
  std::cerr << "Could not save fingerprint counter\n";
  return false;
}

}  // namespace

fingerEventInterFace::fingerEventInterFace() {
  fingerEventInterFace_ = this;
  std::ifstream file(kFingerNumberPath, std::ios::binary);
  file.read(reinterpret_cast<char *>(&finger_num), sizeof(finger_num));
}

static void MYUSART_SendData(u8 data) {
  const auto byte = static_cast<char>(data);
  fingerEventInterFace_->UartSendData_(&byte, 1);
}

// Send packet header
static void SendHead(void) {
  beginReply();
  MYUSART_SendData(0xEF);
  MYUSART_SendData(0x01);
}

// Send module address
static void SendAddr(void) {
  MYUSART_SendData(AS608Addr >> 24);
  MYUSART_SendData(AS608Addr >> 16);
  MYUSART_SendData(AS608Addr >> 8);
  MYUSART_SendData(AS608Addr);
}

// Send packet length
static void SendFlag(u8 flag) { MYUSART_SendData(flag); }

static void SendLength(int length) {
  MYUSART_SendData(length >> 8);
  MYUSART_SendData(length);
}

// Send command code
static void Sendcmd(u8 cmd) { MYUSART_SendData(cmd); }

// Send checksum
static void SendCheck(u16 check) {
  MYUSART_SendData(check >> 8);
  MYUSART_SendData(check);
}

void fingerEventInterFace::hasEvent(
    dataFingerImpl::serial_with_params_event &e) {
  if (e.event_type != dataFingerImpl::SERIAL_RECEIVE_EVENT) return;
  std::lock_guard<std::mutex> lock(replyMutex);
  if (!awaitingReply) return;
  reply.append(e.params, e.size);
  if (reply.ready()) replyReady.notify_one();
}

void fingerEventInterFace::deviceCheck(void) {
  std::lock_guard<std::mutex> lock(commandMutex);
  beginReply();
  u8 data[16] = {0xEF, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x00,
                 0x07, 0x13, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1b};
  for (int i = 0; i < 16; i++) {
    MYUSART_SendData(data[i]);
  }
  const auto *ack = JudgeStr(2000);
  if (!ack || ack[9] != 0) std::cerr << "Fingerprint device check failed\n";
}

// PS_GetImage: capture fingerprint image
// Function: Detect if finger is placed and capture fingerprint image to ImageBuffer.
// Returns confirmation code from module
u8 fingerEventInterFace::PS_GetImage(void) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet flag
  SendLength(0x03);
  Sendcmd(0x01);
  temp = 0x01 + 0x03 + 0x01;
  SendCheck(temp);
  data = JudgeStr(2000);
  if (data)
    ensure = data[9];
  else
    ensure = 0xff;
  return ensure;
}

// PS_GenChar: generate feature from captured image
// Function: Convert raw image in ImageBuffer into fingerprint feature and store in CharBuffer1 or CharBuffer2
// Parameter: BufferID --> CharBuffer1: 0x01, CharBuffer2: 0x02
// Returns confirmation code from module
u8 fingerEventInterFace::PS_GenChar(u8 BufferID) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet flag
  SendLength(0x04);
  Sendcmd(0x02);
  MYUSART_SendData(BufferID);
  temp = 0x01 + 0x04 + 0x02 + BufferID;
  SendCheck(temp);
  data = JudgeStr(2000);
  if (data)
    ensure = data[9];
  else
    ensure = 0xff;
  return ensure;
}

// PS_Match: match two fingerprint features
// Function: Compare feature data in CharBuffer1 and CharBuffer2 for a match
// Returns confirmation code
u8 fingerEventInterFace::PS_Match(void) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet flag
  SendLength(0x03);
  Sendcmd(0x03);
  temp = 0x01 + 0x03 + 0x03;
  SendCheck(temp);
  // PS_Match returns a two-byte score after the confirmation code.
  data = JudgeStr(2000, 2);
  if (data)
    ensure = data[9];
  else
    ensure = 0xff;
  return ensure;
}

// PS_Search: search fingerprint template
// Function: Search entire or partial database using feature in CharBuffer1 or CharBuffer2. Returns match page ID if found.
// Parameter: BufferID (CharBuffer1/2), StartPage, PageNum, SearchResult* p
// Returns confirmation code and match result (pageID, match score)
u8 fingerEventInterFace::PS_Search(u8 BufferID, u16 StartPage, u16 PageNum,
                                   SearchResult *p) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet flag
  SendLength(0x08);
  Sendcmd(0x04);
  MYUSART_SendData(BufferID);
  MYUSART_SendData(StartPage >> 8);
  MYUSART_SendData(StartPage);
  MYUSART_SendData(PageNum >> 8);
  MYUSART_SendData(PageNum);
  temp = 0x01 + 0x08 + 0x04 + BufferID + (StartPage >> 8) + (u8)StartPage +
         (PageNum >> 8) + (u8)PageNum;
  SendCheck(temp);
  data = JudgeStr(2000, 4);
  ensure = data ? data[9] : 0xff;
  if (ensure == 0) {
    p->pageID = (data[10] << 8) + data[11];
    p->mathscore = (data[12] << 8) + data[13];
  }
  return ensure;
}
// Merge features to generate fingerprint template - PS_RegModel
// Function: Merge fingerprint features in CharBuffer1 and CharBuffer2
// The result is stored in both CharBuffer1 and CharBuffer2
// Return: confirmation code from the module
u8 fingerEventInterFace::PS_RegModel(void) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet identifier
  SendLength(0x03);
  Sendcmd(0x05);
  temp = 0x01 + 0x03 + 0x05;
  SendCheck(temp);
  data = JudgeStr(2000);
  if (data)
    ensure = data[9];
  else
    ensure = 0xff;
  return ensure;
}

// Store template - PS_StoreChar
// Function: Store the template in CharBuffer1 or CharBuffer2 into the specified flash PageID
// Parameters: BufferID @ref CharBuffer1: 0x01, CharBuffer2: 0x02
//             PageID: template location index in fingerprint library
// Return: confirmation code from the module
u8 fingerEventInterFace::PS_StoreChar(u8 BufferID, u16 PageID) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet identifier
  SendLength(0x06);
  Sendcmd(0x06);
  MYUSART_SendData(BufferID);
  MYUSART_SendData(PageID >> 8);
  MYUSART_SendData(PageID);
  temp = 0x01 + 0x06 + 0x06 + BufferID + (PageID >> 8) + (u8)PageID;
  SendCheck(temp);
  data = JudgeStr(2000);
  if (data)
    ensure = data[9];
  else
    ensure = 0xff;
  return ensure;
}

// Delete template - PS_DeletChar
// Function: Delete N fingerprint templates starting from PageID in flash database
// Parameters: PageID - template start index; N - number of templates to delete
// Return: confirmation code from the module
u8 fingerEventInterFace::PS_DeletChar(u16 PageID, u16 N) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet identifier
  SendLength(0x07);
  Sendcmd(0x0C);
  MYUSART_SendData(PageID >> 8);
  MYUSART_SendData(PageID);
  MYUSART_SendData(N >> 8);
  MYUSART_SendData(N);
  temp = 0x01 + 0x07 + 0x0C + (PageID >> 8) + (u8)PageID + (N >> 8) + (u8)N;
  SendCheck(temp);
  data = JudgeStr(2000);
  if (data)
    ensure = data[9];
  else
    ensure = 0xff;
  return ensure;
}

// Clear fingerprint database - PS_Empty
// Function: Delete all fingerprint templates in flash database
// Parameters: None
// Return: confirmation code from the module
u8 fingerEventInterFace::PS_Empty(void) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet identifier
  SendLength(0x03);
  Sendcmd(0x0D);
  temp = 0x01 + 0x03 + 0x0D;
  SendCheck(temp);
  data = JudgeStr(2000);
  if (data)
    ensure = data[9];
  else
    ensure = 0xff;
  return ensure;
}

// Write system register - PS_WriteReg
// Function: Write to module's system register
// Parameters: RegNum - register number (4/5/6), DATA - value to write
// Return: confirmation code from the module
u8 fingerEventInterFace::PS_WriteReg(u8 RegNum, u8 DATA) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet identifier
  SendLength(0x05);
  Sendcmd(0x0E);
  MYUSART_SendData(RegNum);
  MYUSART_SendData(DATA);
  temp = RegNum + DATA + 0x01 + 0x05 + 0x0E;
  SendCheck(temp);
  data = JudgeStr(2000);
  if (data)
    ensure = data[9];
  else
    ensure = 0xff;
  if (ensure == 0)
    printf("\r\nSet parameter success!");
  else
    printf("\r\n%s", EnsureMessage(ensure));
  return ensure;
}

// Read system basic parameters - PS_ReadSysPara
// Function: Read basic parameters from the module (baud rate, package size, etc.)
// Parameters: None
// Return: confirmation code + parameter content (16 bytes)
u8 fingerEventInterFace::PS_ReadSysPara(SysPara *p) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet identifier
  SendLength(0x03);
  Sendcmd(0x0F);
  temp = 0x01 + 0x03 + 0x0F;
  SendCheck(temp);
  data = JudgeStr(1000, 16);
  ensure = data ? data[9] : 0xff;
  if (ensure == 0) {
    p->PS_max = (data[14] << 8) + data[15];
    p->PS_level = data[17];
    p->PS_addr =
        (data[18] << 24) + (data[19] << 16) + (data[20] << 8) + data[21];
    p->PS_size = data[23];
    p->PS_N = data[25];
  }
  if (ensure == 0x00) {
    printf("\r\nMax fingerprint capacity = %d", p->PS_max);
    printf("\r\nMatch level = %d", p->PS_level);
    printf("\r\nAddress = %x", p->PS_addr);
    printf("\r\nBaud rate = %d", p->PS_N * 9600);
  } else
    printf("\r\n%s", EnsureMessage(ensure));
  return ensure;
}

// Set module address - PS_SetAddr
// Function: Set the address of the fingerprint module
// Parameters: PS_addr - target address
// Return: confirmation code from the module
u8 fingerEventInterFace::PS_SetAddr(u32 PS_addr) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet identifier
  SendLength(0x07);
  Sendcmd(0x15);
  MYUSART_SendData(PS_addr >> 24);
  MYUSART_SendData(PS_addr >> 16);
  MYUSART_SendData(PS_addr >> 8);
  MYUSART_SendData(PS_addr);
  temp = 0x01 + 0x07 + 0x15 + (u8)(PS_addr >> 24) + (u8)(PS_addr >> 16) +
         (u8)(PS_addr >> 8) + (u8)PS_addr;
  SendCheck(temp);
  AS608Addr = PS_addr;  // Update address after command sent
  data = JudgeStr(2000);
  if (data)
    ensure = data[9];
  else
    ensure = 0xff;
  AS608Addr = PS_addr;
  if (ensure == 0x00)
    printf("\r\nSet address success!");
  else
    printf("\r\n%s", EnsureMessage(ensure));
  return ensure;
}

// PS_WriteNotepad: Write to user notepad (flash memory)
// Function: The module provides 256 bytes of flash memory for user notes,
// logically divided into 16 pages
// Parameters: NotePageNum (0~15), Byte32 (32 bytes of content to write)
// Return: confirmation code from the module
u8 fingerEventInterFace::PS_WriteNotepad(u8 NotePageNum, u8 *Byte32) {
  u16 temp = 0;
  u8 ensure, i;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet identifier
  SendLength(36);
  Sendcmd(0x18);
  MYUSART_SendData(NotePageNum);
  for (i = 0; i < 32; i++) {
    MYUSART_SendData(Byte32[i]);
    temp += Byte32[i];
  }
  temp = 0x01 + 36 + 0x18 + NotePageNum + temp;
  SendCheck(temp);
  data = JudgeStr(2000);
  if (data)
    ensure = data[9];
  else
    ensure = 0xff;
  return ensure;
}
// Read notepad - PS_ReadNotepad
// Function: Read 128 bytes of user data from the FLASH notepad area
// Parameter: NotePageNum (0~15)
// Return: confirmation code + user data
u8 fingerEventInterFace::PS_ReadNotepad(u8 NotePageNum, u8 *Byte32) {
  u16 temp;
  u8 ensure, i;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet flag
  SendLength(0x04);
  Sendcmd(0x19);
  MYUSART_SendData(NotePageNum);
  temp = 0x01 + 0x04 + 0x19 + NotePageNum;
  SendCheck(temp);
  data = JudgeStr(2000, 32);
  ensure = data ? data[9] : 0xff;
  if (ensure == 0) {
    for (i = 0; i < 32; i++) {
      Byte32[i] = data[10 + i];
    }
  }
  return ensure;
}

// High-speed search - PS_HighSpeedSearch
// Function: Use features in CharBuffer1 or CharBuffer2 to quickly search the fingerprint library.
// If a match is found, returns the matched page ID. This command is effective when the fingerprint
// is well registered in the library.
// Parameters: BufferID, StartPage, PageNum
// Return: confirmation code + match page ID
u8 fingerEventInterFace::PS_HighSpeedSearch(u8 BufferID, u16 StartPage,
                                            u16 PageNum, SearchResult *p) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet flag
  SendLength(0x08);
  Sendcmd(0x1b);
  MYUSART_SendData(BufferID);
  MYUSART_SendData(StartPage >> 8);
  MYUSART_SendData(StartPage);
  MYUSART_SendData(PageNum >> 8);
  MYUSART_SendData(PageNum);
  temp = 0x01 + 0x08 + 0x1b + BufferID + (StartPage >> 8) + (u8)StartPage +
         (PageNum >> 8) + (u8)PageNum;
  SendCheck(temp);
  data = JudgeStr(2000, 4);
  ensure = data ? data[9] : 0xff;
  if (ensure == 0) {
    p->pageID = (data[10] << 8) + data[11];
    p->mathscore = (data[12] << 8) + data[13];
  }
  return ensure;
}

// Read number of valid fingerprint templates - PS_ValidTempleteNum
// Function: Read the number of valid fingerprint templates
// Parameter: None
// Return: confirmation code + number of valid templates (ValidN)
u8 fingerEventInterFace::PS_ValidTempleteNum(u16 *ValidN) {
  u16 temp;
  u8 ensure;
  const u8 *data;
  SendHead();
  SendAddr();
  SendFlag(0x01);  // command packet flag
  SendLength(0x03);
  Sendcmd(0x1d);
  temp = 0x01 + 0x03 + 0x1d;
  SendCheck(temp);
  data = JudgeStr(2000, 2);
  ensure = data ? data[9] : 0xff;
  if (ensure == 0) {
    *ValidN = (data[10] << 8) + data[11];
  }

  if (ensure == 0x00) {
    printf("\r\nValid fingerprint count = %d", (data[10] << 8) + data[11]);
  } else
    printf("\r\n%s", EnsureMessage(ensure));
  return ensure;
}

// Handshake with AS608 - PS_HandShake
// Parameter: PS_Addr (pointer to address)
// Description: The module returns its current (correct) address
u8 fingerEventInterFace::PS_HandShake(u32 *PS_Addr) {
  SendHead();
  SendAddr();
  MYUSART_SendData(0X01);
  MYUSART_SendData(0X00);
  MYUSART_SendData(0X00);
  const auto *data = JudgeStr(200);
  if (!data || data[9] != 0) return 1;
  *PS_Addr = AS608Addr;
  return 0;
}

// Parse response confirmation code - EnsureMessage
// Function: Translate confirmation code to readable error message
// Parameter: ensure
const char *fingerEventInterFace::EnsureMessage(u8 ensure) {
  const char *p;
  switch (ensure) {
    case 0x00:
      p = "OK";
      break;
    case 0x01:
      p = "data package receive error";
      break;
    case 0x02:
      p = "no finger";
      break;
    case 0x03:
      p = "store finger failed";
      break;
    case 0x04:
      p = "finger is too shallow or dry";
      break;
    case 0x05:
      p = "finger is too deep or moist";
      break;
    case 0x06:
      p = "finger image is too chaos";
      break;
    case 0x07:
      p = "There are too few fingerprint features";
      break;
    case 0x08:
      p = "Fingerprints don't match";
      break;
    case 0x09:
      p = "No fingerprints were found";
      break;
    case 0x0a:
      p = "Feature merge failed";
      break;
    case 0x0b:
      p = "The address number is out of range";
      break;
    case 0x10:
      p = "Failed to delete the template";
      break;
    case 0x11:
      p = "Failed to clear the fingerprint database";
      break;
    case 0x15:
      p = "There is no valid map in the buffer";
      break;
    case 0x18:
      p = "Error reading and writing FLASH";
      break;
    case 0x19:
      p = "Undefined errors";
      break;
    case 0x1a:
      p = "Invalid register number";
      break;
    case 0x1b:
      p = "The contents of the register are incorrect";
      break;
    case 0x1c:
      p = "Notepad page numbering is incorrect";
      break;
    case 0x1f:
      p = "The fingerprint bank is full";
      break;
    case 0x20:
      p = "The address is incorrect";
      break;
    default:
      p = "The return confirmation code is incorrect";
      break;
  }
  return p;
}


// Enroll two samples of the same finger and store the merged template.
bool fingerEventInterFace::Add_FR(void) {
  std::lock_guard<std::mutex> lock(commandMutex);
  if (finger_num >= kLastPage) return false;

  for (const u8 buffer : {CharBuffer1, CharBuffer2}) {
    promptForFinger();
    if (!fingerprint::captureImage([this] { return PS_GetImage(); },
                                   waitForNextScan) ||
        PS_GenChar(buffer) != 0) {
      return false;
    }
  }

  const u8 next = finger_num + 1;
  if (PS_Match() != 0 || PS_RegModel() != 0 ||
      PS_StoreChar(CharBuffer2, next) != 0) {
    return false;
  }
  finger_num = next;
  return saveFingerNumber(finger_num);
}

bool fingerEventInterFace::press_FR(void) {
  std::lock_guard<std::mutex> lock(commandMutex);
  promptForFinger();
  SearchResult match{};
  const bool matched = fingerprint::verify(
      [this] { return PS_GetImage(); },
      [this] { return PS_GenChar(CharBuffer1); },
      [this, &match] {
        return PS_HighSpeedSearch(CharBuffer1, 0, kLastPage + 1, &match);
      },
      waitForNextScan);
  return matched && match.pageID <= kLastPage;
}

// PS_Empty clears the whole template database.
bool fingerEventInterFace::Del_FR(void) {
  std::lock_guard<std::mutex> lock(commandMutex);
  if (PS_Empty() != 0) return false;
  finger_num = 0;
  return saveFingerNumber(finger_num);
}
