#include "firmware_issue_names.h"

const char *a64_firmware_issue_name(a64_firmware_issue issue) {
  switch (issue) {
  case A64_FIRMWARE_ISSUE_MISSING:
    return "missing";
  case A64_FIRMWARE_ISSUE_BAD_SIZE:
    return "wrong size";
  case A64_FIRMWARE_ISSUE_ALLOCATION:
    return "allocation failed";
  case A64_FIRMWARE_ISSUE_HALTED:
    return "CPU halted during boot";
  case A64_FIRMWARE_ISSUE_READY_NOT_VISIBLE:
    return "READY screen was not visible";
  case A64_FIRMWARE_ISSUE_READY_TIMEOUT:
    return "READY screen timed out";
  case A64_FIRMWARE_ISSUE_BAD_CARTRIDGE:
    return "malformed cartridge ROM";
  case A64_FIRMWARE_ISSUE_CARTRIDGE_ENTRY_TIMEOUT:
    return "cartridge cold-start entry timed out";
  case A64_FIRMWARE_ISSUE_ULTIMAX_VECTOR:
    return "Ultimax reset vector is outside cartridge ROM";
  case A64_FIRMWARE_ISSUE_BAD_DESCRIPTOR:
    return "inconsistent banked-mapper descriptor";
  case A64_FIRMWARE_ISSUE_NONE:
  default:
    return "unknown";
  }
}
