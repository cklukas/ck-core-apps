##########################################################################
#
#   ck-core-apps.fp
#
#   Layer 2 CDE Front Panel drop-in overlay for CK Core Apps.
#   Installed under /etc/dt/appconfig/types/C/ck-core-apps.fp.
#
#   Uses CDE's native DELETE True + additive SUBPANEL / CONTROL merging
#   on top of the standalone ck-core-cde dtwm.fp base panel.
#
##########################################################################
set DtDbVersion=1.0

# ------------------------------------------------------------------------
# 1. Remove base controls/subpanels replaced by CK Core Apps
# ------------------------------------------------------------------------

CONTROL Printer
{
  TYPE                  icon
  CONTAINER_NAME        Top
  CONTAINER_TYPE        BOX
  DELETE                True
}

SUBPANEL PersPrintersSubpanel
{
  CONTAINER_NAME        Printer
  DELETE                True
}

CONTROL InfoManager
{
  TYPE                  icon
  CONTAINER_NAME        Top
  CONTAINER_TYPE        BOX
  DELETE                True
}

SUBPANEL InfoManagerSubpanel
{
  CONTAINER_NAME        InfoManager
  DELETE                True
}

CONTROL Help
{
  TYPE                  icon
  CONTAINER_NAME        Top
  CONTAINER_TYPE        BOX
  DELETE                True
}

SUBPANEL HelpSubpanel
{
  CONTAINER_NAME        Help
  DELETE                True
}

CONTROL SwitchBlank
{
  TYPE                  blank
  CONTAINER_NAME        Switch
  CONTAINER_TYPE        SWITCH
  DELETE                True
}

CONTROL Calculator
{
  TYPE                  icon
  CONTAINER_NAME        PersAppsSubpanel
  CONTAINER_TYPE        SUBPANEL
  DELETE                True
}

# ------------------------------------------------------------------------
# 2. Central Switch: Notifications lamp (Slot 3)
# ------------------------------------------------------------------------

CONTROL Notifications
{
  TYPE                  icon
  CONTAINER_NAME        Switch
  CONTAINER_TYPE        SWITCH
  POSITION_HINTS        3
  ICON                  Fpnotif
  ALTERNATE_ICON        FpnotifA
  MONITOR_TYPE          file
  FILE_NAME             $HOME/.dt/notifications.unread
  LABEL                 Notifications
  PUSH_ACTION           CkNotify
  HELP_TOPIC            FPOnItemSwitch
  HELP_VOLUME           FPanel
}

# ------------------------------------------------------------------------
# 3. Main Panel (BOX Top): Web Browser (Slot 9) & Audio Player (Slot 12)
# ------------------------------------------------------------------------

CONTROL WebBrowser
{
  TYPE                  icon
  CONTAINER_NAME        Top
  CONTAINER_TYPE        BOX
  POSITION_HINTS        9
  ICON                  SDtwebbr
  LABEL                 Web Browser
  PUSH_ACTION           CkBrowser
  DROP_ACTION           CkBrowser
  PUSH_RECALL           True
  CLIENT_NAME           ck-browser
  HELP_TOPIC            FPOnItemFrontPanel
  HELP_VOLUME           FPanel
}

CONTROL AudioPlayer
{
  TYPE                  icon
  CONTAINER_NAME        Top
  CONTAINER_TYPE        BOX
  POSITION_HINTS        12
  ICON                  Fpaudio
  LABEL                 Audio Player
  PUSH_ACTION           CkAudio
  DROP_ACTION           CkAudio
  PUSH_RECALL           True
  CLIENT_NAME           ck-audio
  HELP_TOPIC            FPOnItemFrontPanel
  HELP_VOLUME           FPanel
}

# ------------------------------------------------------------------------
# 4. New Subpanel: CompanionsSubpanel on Clock
# ------------------------------------------------------------------------

SUBPANEL CompanionsSubpanel
{
  CONTAINER_NAME        Clock
  TITLE                 Desktop Companions
}

CONTROL CkClockCtrl
{
  TYPE                  icon
  CONTAINER_NAME        CompanionsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        1
  ICON                  Dtdgclk
  LABEL                 CK Clock
  PUSH_ACTION           CkClock
  HELP_TOPIC            FPOnItemClock
  HELP_VOLUME           FPanel
}

CONTROL CkLoadCtrl
{
  TYPE                  icon
  CONTAINER_NAME        CompanionsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        2
  ICON                  Dtload
  LABEL                 System Load
  PUSH_ACTION           CkLoad
  HELP_TOPIC            FPOnItemClock
  HELP_VOLUME           FPanel
}

CONTROL CkCoinsCtrl
{
  TYPE                  icon
  CONTAINER_NAME        CompanionsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        3
  ICON                  Dtsprds
  LABEL                 Crypto & Coins
  PUSH_ACTION           CkCoins
  HELP_TOPIC            FPOnItemClock
  HELP_VOLUME           FPanel
}

CONTROL CkEyesCtrl
{
  TYPE                  icon
  CONTAINER_NAME        CompanionsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        4
  ICON                  Dtview
  LABEL                 CK Eyes
  PUSH_ACTION           CkEyes
  HELP_TOPIC            FPOnItemClock
  HELP_VOLUME           FPanel
}

# ------------------------------------------------------------------------
# 5. New Subpanel: ScheduleSubpanel on Date (Calendar)
# ------------------------------------------------------------------------

SUBPANEL ScheduleSubpanel
{
  CONTAINER_NAME        Date
  TITLE                 Calendar & Tasks
}

CONTROL CkTodoCtrl
{
  TYPE                  icon
  CONTAINER_NAME        ScheduleSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        1
  ICON                  DtCMtdo
  LABEL                 CK Todo
  PUSH_ACTION           CkTodoGui
  PUSH_RECALL           True
  CLIENT_NAME           ck-todo-gui
  HELP_TOPIC            FPOnItemDate
  HELP_VOLUME           FPanel
}

# ------------------------------------------------------------------------
# 6. New Subpanel: FilesSubpanel on Home
# ------------------------------------------------------------------------

SUBPANEL FilesSubpanel
{
  CONTAINER_NAME        Home
  TITLE                 Files & Viewers
}

CONTROL CkPdfCtrl
{
  TYPE                  icon
  CONTAINER_NAME        FilesSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        1
  ICON                  Dtps
  LABEL                 PDF Viewer
  PUSH_ACTION           CkPdf
  DROP_ACTION           CkPdf
  HELP_TOPIC            FPOnItemHome
  HELP_VOLUME           FPanel
}

CONTROL CkViewCtrl
{
  TYPE                  icon
  CONTAINER_NAME        FilesSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        2
  ICON                  Dtimage
  LABEL                 Image Viewer
  PUSH_ACTION           CkView
  DROP_ACTION           CkView
  HELP_TOPIC            FPOnItemHome
  HELP_VOLUME           FPanel
}

CONTROL CkGrabCtrl
{
  TYPE                  icon
  CONTAINER_NAME        FilesSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        3
  ICON                  camera
  LABEL                 Screen Capture
  PUSH_ACTION           CkGrab
  HELP_TOPIC            FPOnItemHome
  HELP_VOLUME           FPanel
}

# ------------------------------------------------------------------------
# 7. Extend PersAppsSubpanel on TextEditor
# ------------------------------------------------------------------------

CONTROL CkCalcCtrl
{
  TYPE                  icon
  CONTAINER_NAME        PersAppsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        2
  ICON                  Dtcalc
  LABEL                 Calculator
  PUSH_ACTION           CkCalc
  PUSH_RECALL           True
  CLIENT_NAME           ck-calc
  HELP_TOPIC            FPOnItemTextEditor
  HELP_VOLUME           FPanel
}

CONTROL CkCharMapCtrl
{
  TYPE                  icon
  CONTAINER_NAME        PersAppsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        4
  ICON                  Dtkey
  LABEL                 Character Map
  PUSH_ACTION           CkCharMap
  PUSH_RECALL           True
  CLIENT_NAME           ck-character-map
  HELP_TOPIC            FPOnItemTextEditor
  HELP_VOLUME           FPanel
}

# ------------------------------------------------------------------------
# 8. New Subpanel: MediaSubpanel on AudioPlayer
# ------------------------------------------------------------------------

SUBPANEL MediaSubpanel
{
  CONTAINER_NAME        AudioPlayer
  TITLE                 Multimedia
}

CONTROL CkVideoCtrl
{
  TYPE                  icon
  CONTAINER_NAME        MediaSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        1
  ICON                  Fpvideo
  LABEL                 Video Player
  PUSH_ACTION           CkVideo
  DROP_ACTION           CkVideo
  HELP_TOPIC            FPOnItemFrontPanel
  HELP_VOLUME           FPanel
}

CONTROL CkMidiCtrl
{
  TYPE                  icon
  CONTAINER_NAME        MediaSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        2
  ICON                  Fpmidi
  LABEL                 MIDI Player
  PUSH_ACTION           CkMidi
  DROP_ACTION           CkMidi
  HELP_TOPIC            FPOnItemFrontPanel
  HELP_VOLUME           FPanel
}

CONTROL CkMixerCtrl
{
  TYPE                  icon
  CONTAINER_NAME        MediaSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        3
  ICON                  Dtaudio
  LABEL                 Audio Mixer
  PUSH_ACTION           CkMixer
  PUSH_RECALL           True
  CLIENT_NAME           ck-mixer
  HELP_TOPIC            FPOnItemFrontPanel
  HELP_VOLUME           FPanel
}

CONTROL CkSoundCtrl
{
  TYPE                  icon
  CONTAINER_NAME        MediaSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        4
  ICON                  Fpsound
  LABEL                 Sound & MIDI
  PUSH_ACTION           CkSound
  PUSH_RECALL           True
  CLIENT_NAME           ck-sound
  HELP_TOPIC            FPOnItemFrontPanel
  HELP_VOLUME           FPanel
}

# ------------------------------------------------------------------------
# 9. Extend SystemSubpanel on Style
# ------------------------------------------------------------------------

CONTROL CkAdminCtrl
{
  TYPE                  icon
  CONTAINER_NAME        SystemSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        2
  ICON                  Dtasys
  LABEL                 System Administration
  PUSH_ACTION           CkAdmin
  PUSH_RECALL           True
  CLIENT_NAME           ck-admin
  HELP_TOPIC            FPOnItemStyle
  HELP_VOLUME           FPanel
}

CONTROL CkTasksCtrl
{
  TYPE                  icon
  CONTAINER_NAME        SystemSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        3
  ICON                  DtSystem
  LABEL                 Task Manager
  PUSH_ACTION           CkTasks
  PUSH_RECALL           True
  CLIENT_NAME           ck-tasks
  HELP_TOPIC            FPOnItemStyle
  HELP_VOLUME           FPanel
}

CONTROL SysStatus
{
  TYPE                  icon
  CONTAINER_NAME        SystemSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        4
  ICON                  Fpstatus
  LABEL                 System Status & Tray
  PUSH_ACTION           CkStatus
  HELP_TOPIC            FPOnItemStyle
  HELP_VOLUME           FPanel
}

CONTROL PowerBattery
{
  TYPE                  icon
  CONTAINER_NAME        SystemSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        5
  ICON                  Fppower
  LABEL                 Power & Battery
  PUSH_ACTION           CkPower
  HELP_TOPIC            FPOnItemStyle
  HELP_VOLUME           FPanel
}

CONTROL NetWifi
{
  TYPE                  icon
  CONTAINER_NAME        SystemSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        6
  ICON                  Fpnet
  LABEL                 Network & Wi-Fi
  PUSH_ACTION           CkNetwork
  HELP_TOPIC            FPOnItemStyle
  HELP_VOLUME           FPanel
}

CONTROL BluetoothCtrl
{
  TYPE                  icon
  CONTAINER_NAME        SystemSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        7
  ICON                  Fpbt
  LABEL                 Bluetooth
  PUSH_ACTION           CkBluetooth
  HELP_TOPIC            FPOnItemStyle
  HELP_VOLUME           FPanel
}

CONTROL PrintManagerCtrl
{
  TYPE                  icon
  CONTAINER_NAME        SystemSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        8
  ICON                  FpPrtmg
  LABEL                 Print Manager
  PUSH_ACTION           DtPrintManager
  PUSH_RECALL           True
  CLIENT_NAME           dtprintinfo
  DROP_ACTION           DtPrint
  DROP_ANIMATION        PrinterDrop
  HELP_TOPIC            _hometopic
  HELP_VOLUME           Printmgr
}

CONTROL CkMagnifierCtrl
{
  TYPE                  icon
  CONTAINER_NAME        SystemSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        9
  ICON                  Dthsrc
  LABEL                 Screen Magnifier
  PUSH_ACTION           CkMagnifier
  PUSH_RECALL           True
  CLIENT_NAME           ck-magnifier
  HELP_TOPIC            FPOnItemStyle
  HELP_VOLUME           FPanel
}

# ------------------------------------------------------------------------
# 10. Extend AppsSubpanel on Applications
# ------------------------------------------------------------------------

CONTROL QuickLaunchCtrl
{
  TYPE                  icon
  CONTAINER_NAME        AppsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        2
  ICON                  Dtapps
  LABEL                 Quick Launch (Super)
  PUSH_ACTION           CkLaunch
  HELP_TOPIC            FPOnItemAppMgr
  HELP_VOLUME           FPanel
}

CONTROL SoftwareCenterCtrl
{
  TYPE                  icon
  CONTAINER_NAME        AppsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        3
  ICON                  Dtadskt
  LABEL                 Software & Updates
  PUSH_ACTION           CkSoftwareCenter
  HELP_TOPIC            FPOnItemAppMgr
  HELP_VOLUME           FPanel
}

CONTROL CkMinesCtrl
{
  TYPE                  icon
  CONTAINER_NAME        AppsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        4
  ICON                  ck-mines
  LABEL                 Minesweeper
  PUSH_ACTION           CkMines
  HELP_TOPIC            FPOnItemAppMgr
  HELP_VOLUME           FPanel
}

CONTROL CkNibblesCtrl
{
  TYPE                  icon
  CONTAINER_NAME        AppsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        5
  ICON                  ck-nibbles
  LABEL                 Nibbles
  PUSH_ACTION           CkNibbles
  HELP_TOPIC            FPOnItemAppMgr
  HELP_VOLUME           FPanel
}

CONTROL CkSeaBattleCtrl
{
  TYPE                  icon
  CONTAINER_NAME        AppsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        7
  ICON                  ck-seabattle
  LABEL                 Sea Battle
  PUSH_ACTION           CkSeaBattle
  HELP_TOPIC            FPOnItemAppMgr
  HELP_VOLUME           FPanel
}

CONTROL InfoHelpCtrl
{
  TYPE                  icon
  CONTAINER_NAME        AppsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        8
  ICON                  Fphelp
  LABEL                 Help & Information
  PUSH_ACTION           Dthelpview
  PUSH_RECALL           True
  CLIENT_NAME           dthelpview
  HELP_TOPIC            FPOnItemHelpMgr
  HELP_VOLUME           FPanel
}

CONTROL OnItemHelpCtrl
{
  TYPE                  icon
  CONTAINER_NAME        AppsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        9
  ICON                  DthonFP
  LABEL                 On Item Help
  PUSH_ACTION           FPOnItemHelp
  HELP_TOPIC            FPOnItemOnItem
  HELP_VOLUME           FPanel
}

CONTROL CkAboutCtrl
{
  TYPE                  icon
  CONTAINER_NAME        AppsSubpanel
  CONTAINER_TYPE        SUBPANEL
  POSITION_HINTS        10
  ICON                  ck-core
  LABEL                 About CK-Core
  PUSH_ACTION           CkAbout
  HELP_TOPIC            FPOnItemAppMgr
  HELP_VOLUME           FPanel
}
