Scriptname STMConfigMenu extends MCM_ConfigBase Native

Int Function ReadSharedSetting(Int key) Global Native
Int Function SubmitSharedSetting(Int key, Int value) Global Native

Int Property CanEdit Auto
Int Property AccessState Auto
Int Property NeverEdit Auto
Int Property Difficulty Auto
Int Property Greetings Auto
Int Property PvP Auto
Int Property Calendar Auto
Int Property AutoJoin Auto
Int Property ConsoleCommands Auto
Int Property TimeScale Auto
Int Property PeriodicSaveMinutes Auto

Function RefreshSharedSettings()
    AccessState = ReadSharedSetting(0)
    CanEdit = 0
    If AccessState == 2
        CanEdit = 1
    EndIf
    Difficulty = ReadSharedSetting(1)
    Greetings = ReadSharedSetting(2)
    PvP = ReadSharedSetting(3)
    Calendar = ReadSharedSetting(4)
    AutoJoin = ReadSharedSetting(5)
    ConsoleCommands = ReadSharedSetting(6)
    TimeScale = ReadSharedSetting(7)
    PeriodicSaveMinutes = ReadSharedSetting(8)
    RefreshMenu()
EndFunction

Event OnConfigOpen()
    RefreshSharedSettings()
EndEvent

Event OnPageSelect(String pageName)
    RefreshSharedSettings()
EndEvent

Event OnSettingChange(String settingID)
    If ReadSharedSetting(0) == 2
        If settingID == "STM_Difficulty"
            SubmitSharedSetting(1, Difficulty)
        ElseIf settingID == "STM_Greetings"
            SubmitSharedSetting(2, Greetings)
        ElseIf settingID == "STM_PvP"
            SubmitSharedSetting(3, PvP)
        ElseIf settingID == "STM_Calendar"
            SubmitSharedSetting(4, Calendar)
        ElseIf settingID == "STM_AutoJoin"
            SubmitSharedSetting(5, AutoJoin)
        ElseIf settingID == "STM_ConsoleCommands"
            SubmitSharedSetting(6, ConsoleCommands)
        ElseIf settingID == "STM_TimeScale"
            SubmitSharedSetting(7, TimeScale)
        ElseIf settingID == "STM_PeriodicSaveMinutes"
            SubmitSharedSetting(8, PeriodicSaveMinutes)
        EndIf
    EndIf
    ; A local edit is not acceptance; show the confirmed view until reply.
    If settingID != "bPeerLocator:HUD"
        RefreshSharedSettings()
    EndIf
EndEvent
