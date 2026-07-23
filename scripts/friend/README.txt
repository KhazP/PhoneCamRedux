╔══════════════════════════════════════════════════════════════════════╗
║                                                                        ║
║   PhoneCam - use your Android phone as a wireless webcam (1080p 60fps) ║
║                                                                        ║
╚══════════════════════════════════════════════════════════════════════╝

Your phone becomes a normal webcam called "PhoneCam Virtual Camera" that
works in Windows Camera, Discord, Zoom, Teams, OBS, Google Meet, and more.
It streams over Wi-Fi (no USB cable) and sips bandwidth (~15 Mbit/s).

You need: a Windows 10/11 PC, an Android phone, and BOTH on the same Wi-Fi.
Everything you need is in this folder - nothing else to download or install.


────────────────────────────────────────────────────────────────────────
 STEP 1  -  PHONE  (do this once)
────────────────────────────────────────────────────────────────────────

  1. Copy  PhoneCam.apk  to your phone (email / Google Drive / USB).
  2. Tap it to install. If Android warns about "unknown sources",
     allow it just this once.
  3. Open the "PhoneCam" app and allow the Camera permission.


────────────────────────────────────────────────────────────────────────
 STEP 2  -  PC  (do this once)
────────────────────────────────────────────────────────────────────────

  1. Unzip this folder somewhere easy, like your Desktop.
     >> Keep all the files together. <<

  2. Right-click  "1-Install-PhoneCam.ps1"  ->  "Run with PowerShell".
     Click YES on the blue admin pop-up.

     That's it - Windows now knows about the camera. You never have to
     do Step 2 again.

     (If Windows says running scripts is disabled, open the Start menu,
      type "PowerShell", right-click it, choose "Run as administrator",
      paste this line and press Enter:
          Set-ExecutionPolicy -Scope Process Bypass
      then run the install script again.)


────────────────────────────────────────────────────────────────────────
 STEP 3  -  USE IT  (every time)
────────────────────────────────────────────────────────────────────────

  On the PHONE:
      Open PhoneCam  ->  tap  START.

  On the PC:
      Right-click  "2-Start-PhoneCam.ps1"  ->  "Run with PowerShell".
      Click YES on the admin pop-up. It finds your phone automatically.

  Then:
      Open Windows Camera (or Discord / Zoom / etc.) and choose
      "PhoneCam Virtual Camera" as your camera. You'll see your phone!

  To stop:
      Press  Ctrl + C  in the PhoneCam window, and tap STOP on the phone.

  Want 30fps instead of 60? Open PowerShell in this folder and run:
      .\2-Start-PhoneCam.ps1 -Fps 30


────────────────────────────────────────────────────────────────────────
 IF SOMETHING GOES WRONG
────────────────────────────────────────────────────────────────────────

  Camera is black for a second, then works
      Normal on the very first open - Windows is warming up.
      Just close and reopen the camera app.

  "It can't find my phone"
      * Phone and PC must be on the SAME Wi-Fi (not guest Wi-Fi, no VPN).
      * The PhoneCam app must be open and you must have tapped START.
      * Some routers block phone<->PC traffic ("AP isolation" or
        "client isolation") - turn that off in your router settings.
      * Give it more time to search:
            .\2-Start-PhoneCam.ps1 -DiscoverSeconds 30

  Windows Camera shows an error / no camera
      Re-run "1-Install-PhoneCam.ps1", then reopen the camera app.

  Want to remove PhoneCam completely
      Run "3-Uninstall-PhoneCam.ps1", then delete this folder.


That's everything. Enjoy your new wireless webcam!
