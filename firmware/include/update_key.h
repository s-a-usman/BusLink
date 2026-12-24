// Public half of the key that signs updates. While it is empty, units refuse
// every remote update. Fill it in once with: python tools/release.py new-key
// The private half must never be in this repository.
#pragma once
#define UPDATE_PUBLIC_KEY ""
