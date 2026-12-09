Scriptname STMConfigMenu extends MCM_ConfigBase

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
Int Property PairQuickSaves Auto
Int Property QuickSaveInitiator Auto
Int Property CanSelectQuickSaveInitiator Auto

Function RefreshSharedSettings()
    AccessState = STMSettingsNative.ReadSharedSetting(0)
    CanEdit = 0
    If AccessState == 2
        CanEdit = 1
    EndIf
    Difficulty = STMSettingsNative.ReadSharedSetting(1)
    Greetings = STMSettingsNative.ReadSharedSetting(2)
    PvP = STMSettingsNative.ReadSharedSetting(3)
    Calendar = STMSettingsNative.ReadSharedSetting(4)
    AutoJoin = STMSettingsNative.ReadSharedSetting(5)
    ConsoleCommands = STMSettingsNative.ReadSharedSetting(6)
    TimeScale = STMSettingsNative.ReadSharedSetting(7)
    PeriodicSaveMinutes = STMSettingsNative.ReadSharedSetting(8)
    PairQuickSaves = STMSettingsNative.ReadSharedSetting(9)
    QuickSaveInitiator = STMSettingsNative.ReadSharedSetting(10)
    CanSelectQuickSaveInitiator = STMSettingsNative.ReadSharedSetting(11)
    RefreshMenu()
EndFunction

Event OnConfigOpen()
    RefreshSharedSettings()
EndEvent

Event OnPageSelect(String pageName)
    RefreshSharedSettings()
EndEvent

Event OnSettingChange(String settingID)
    If STMSettingsNative.ReadSharedSetting(0) == 2
        If settingID == "STM_Difficulty"
            STMSettingsNative.SubmitSharedSetting(1, Difficulty)
        ElseIf settingID == "STM_Greetings"
            STMSettingsNative.SubmitSharedSetting(2, Greetings)
        ElseIf settingID == "STM_PvP"
            STMSettingsNative.SubmitSharedSetting(3, PvP)
        ElseIf settingID == "STM_Calendar"
            STMSettingsNative.SubmitSharedSetting(4, Calendar)
        ElseIf settingID == "STM_AutoJoin"
            STMSettingsNative.SubmitSharedSetting(5, AutoJoin)
        ElseIf settingID == "STM_ConsoleCommands"
            STMSettingsNative.SubmitSharedSetting(6, ConsoleCommands)
        ElseIf settingID == "STM_TimeScale"
            STMSettingsNative.SubmitSharedSetting(7, TimeScale)
        ElseIf settingID == "STM_PeriodicSaveMinutes"
            STMSettingsNative.SubmitSharedSetting(8, PeriodicSaveMinutes)
        ElseIf settingID == "STM_PairQuickSaves"
            STMSettingsNative.SubmitSharedSetting(9, PairQuickSaves)
        ElseIf settingID == "STM_QuickSaveInitiator"
            STMSettingsNative.SubmitSharedSetting(10, QuickSaveInitiator)
        EndIf
    EndIf
    ; A local edit is not acceptance; show the confirmed view until reply.
    If settingID != "bPeerLocator:HUD" && settingID != "iPeriodicSlots:Saves" && settingID != "iQuickSlots:Saves"
        RefreshSharedSettings()
    EndIf
EndEvent
