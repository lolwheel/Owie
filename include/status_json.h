#ifndef STATUS_JSON_H
#define STATUS_JSON_H

#include <WString.h>

class BmsRelay;

String buildOwieStatusJson(BmsRelay* relay);

#endif  // STATUS_JSON_H
