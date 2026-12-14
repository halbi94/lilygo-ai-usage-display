// The installer USB drive (tdisplay-s3-usbdrive build only).
//
// While the gadget has never been linked to a computer, plugging it into
// one makes it show up as a small read-only drive named USAGEBUDDY with the
// Mac and Windows installers, a Read Me, the project notes and the source
// code.
// In the default build these calls do nothing.
#pragma once

#ifdef USB_INSTALLER_DRIVE
void usbDriveBegin(bool offer);  // call once from setup()
void usbDriveOffer(bool offer);  // show or hide the drive
bool usbDriveVisible();          // offered, and a computer has the gadget's USB connected
#else
inline void usbDriveBegin(bool) {}
inline void usbDriveOffer(bool) {}
inline bool usbDriveVisible() { return false; }
#endif
