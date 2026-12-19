Quasar hardware test kit @KIT_VERSION@
=====================================

Quasar, graphics driver for NVIDIA GPUs, for Renga. This kit installs it,
tests it on this machine and removes it again. It is a test build.

For Renga image 2026.12.16-batch19-audio-preview, on a PC with a
supported NVIDIA GPU (built and checked for the RTX 5070).

The kit changes nothing until you run install.sh. It never restarts the
machine by itself and never writes to Windows drives.


Steps
-----

1. Copy the kit to Renga.
   Copy the whole folder quasar-kit-@KIT_VERSION@ to a USB stick.
   On Renga, open the stick and drag the folder into your Home folder.

2. Install.
   Open Terminal and type:
       cd ~/quasar-kit-@KIT_VERSION@
       bash install.sh
   It installs Quasar Setup, then the driver through it, and says
   "Installed" at the end. Its output is also saved on the Desktop as
   quasar-install-<date>.txt.

3. Restart Renga.
   The driver only starts after a restart.

4. Run the tests.
   Open Terminal again and type:
       cd ~/quasar-kit-@KIT_VERSION@
       bash test.sh
   It takes about ten minutes. Do not use the machine meanwhile. If OBS
   is installed, the script asks you to do a few things in OBS at the end.
   The tests that froze the machine on 2026-12-19 do not run unless you
   ask for them (only when Quasar asks):
       bash test.sh --risky       also those tests, after the report
       bash test.sh --video       also GPU video decode, after the report
       bash test.sh --only futex-basic   one test only (repeat --only
                                         for more)
       bash test.sh --only soak --soak 30   30 minutes of rendering,
                                         with the GPU's state every 10 s
   To skip a test, put its name on a line of its own in the file
   ~/config/settings/quasar-kit-skip.
   If the machine resets or the screen stops changing for a minute,
   take a photo of it and
   wait two more minutes (Renga may restart by itself and keep a crash
   report). Then restart and run the "collect" command from step 5. The
   kit writes each test's name to disk before it starts, so the report
   shows where it stopped.

5. Find the report.
   It is on the Desktop:
       quasar-report-<date>.txt     the report: send this one
       quasar-report-<date>.tar.gz  every log, if more is asked for
   Copy both to the USB stick, and on Windows put them in
       C:\Quasar\reports\
   If the machine froze during the tests, restart it and run
       bash ~/quasar-kit-@KIT_VERSION@/tools/renga-test.sh collect
   That puts a report of the frozen boot on the Desktop too.

6. Uninstall, when the testing is done.
       cd ~/quasar-kit-@KIT_VERSION@
       bash uninstall.sh
   Then restart Renga.

7. If the display is broken (black screen, no desktop, freeze at boot):
   a. Restart. While Renga starts, hold the Space bar (or Shift) until the
      boot menu appears.
   b. Choose "Select safe mode options" and turn on
      "Disable user add-ons". If the menu has "Native drivers only" or
      "Use fail-safe graphics driver", that works too. Then go back and
      choose "Continue booting".
      Renga now starts without Quasar, which is installed in your home
      packages.
   c. Open Terminal and type:
          cd ~/quasar-kit-@KIT_VERSION@
          bash uninstall.sh
   d. Restart normally.
   If the step 5 report exists, send it. Otherwise run the "collect"
   command from step 5 after step 7 and send that report.


What is in the kit
------------------

  install.sh, test.sh, uninstall.sh   the three scripts above
  packages/   quasar (the driver) and quasar_setup (Quasar Setup)
  bin/        the test programs, prebuilt
  tools/      the test script itself (renga-test.sh)
  KIT-VERSION what this kit was built from
  LICENSE.txt Quasar's licence. The packages carry the licences of
              NVIDIA's open kernel modules and the GSP firmware.

NVIDIA and GeForce are trademarks of NVIDIA Corporation. Quasar is an
independent project, not affiliated with or endorsed by NVIDIA.
