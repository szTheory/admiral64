#ifndef ADMIRAL64_FIRMWARE_ISSUE_NAMES_H
#define ADMIRAL64_FIRMWARE_ISSUE_NAMES_H

#include <admiral64/machine.h>

/* A stable, human-readable name for every firmware issue. The table lives in
 * the edge integration so the machine core stays free of presentation strings
 * and the native tests can assert the names the adapter logs. */
const char *a64_firmware_issue_name(a64_firmware_issue issue);

#endif
