import {
  Component,
  EventEmitter,
  HostListener,
  Output,
  ChangeDetectionStrategy,
} from '@angular/core';
import { TranslocoService } from '@jsverse/transloco';
import { lastValueFrom, map, Observable } from 'rxjs';
import { Tag } from 'src/app/models/tag';
import {
  autoHideTimerLengths,
  FontSize,
  ScreenCorner,
  SettingService,
} from 'src/app/services/setting.service';
import { Sound, SoundService } from '../../services/sound.service';
import { environment } from 'src/environments/environment';
import { HttpClient } from '@angular/common/http';
import { ClientService } from 'src/app/services/client.service';

@Component({
  selector: 'app-settings',
  templateUrl: './settings.component.html',
  styleUrls: ['./settings.component.scss'],
  changeDetection: ChangeDetectionStrategy.Eager,
  standalone: false,
})
export class SettingsComponent {
  readonly availableLanguages = this.translocoService.getAvailableLangs();
  readonly availableFontSizes: { id: FontSize; label: string }[] = [
    { id: FontSize.XS, label: 'COMPONENT.SETTINGS.FONT_SIZES.XS' },
    { id: FontSize.S, label: 'COMPONENT.SETTINGS.FONT_SIZES.S' },
    { id: FontSize.M, label: 'COMPONENT.SETTINGS.FONT_SIZES.M' },
    { id: FontSize.L, label: 'COMPONENT.SETTINGS.FONT_SIZES.L' },
    { id: FontSize.XL, label: 'COMPONENT.SETTINGS.FONT_SIZES.XL' },
  ];
  readonly availableCorners: { id: ScreenCorner; label: string }[] = [
    {
      id: ScreenCorner.TOP_LEFT,
      label: 'COMPONENT.SETTINGS.PARTY_ANCHOR_POSITION.TOP_LEFT',
    },
    {
      id: ScreenCorner.TOP_RIGHT,
      label: 'COMPONENT.SETTINGS.PARTY_ANCHOR_POSITION.TOP_RIGHT',
    },
    {
      id: ScreenCorner.BOTTOM_RIGHT,
      label: 'COMPONENT.SETTINGS.PARTY_ANCHOR_POSITION.BOTTOM_RIGHT',
    },
    {
      id: ScreenCorner.BOTTOM_LEFT,
      label: 'COMPONENT.SETTINGS.PARTY_ANCHOR_POSITION.BOTTOM_LEFT',
    },
  ];
  readonly availableAutoHideTimes = autoHideTimerLengths;

  public settings = this.settingService.settings;
  public autoHideTime: number;
  public partyAnchor: ScreenCorner;
  public partyAnchorOffsetX: number;
  public partyAnchorOffsetY: number;
  public fontSize: FontSize;
  public maxFontSize = Object.values(FontSize).length - 1;
  public minFontSize = 0;

  clientVersion$: Observable<string>;
  isVersionOutdated: Promise<boolean>;

  @Output() public done = new EventEmitter<void>();
  @Output() public settingsUpdated = new EventEmitter<void>();

  constructor(
    private readonly settingService: SettingService,
    private readonly sound: SoundService,
    private readonly translocoService: TranslocoService,
    private readonly http: HttpClient,
    private readonly client: ClientService,
  ) {
    this.clientVersion$ = this.client.versionSet.pipe(
      map(version => version.split('-')[0]),
    );
  }

  diagnosticNote = '';
  selectedScenario = 'CONNECT';
  readonly diagnosticScenarios = [
    {id: 'CONNECT', title: 'Подключение и группа', instruction: 'Подключитесь к одному серверу, создайте группу. Проверьте появление обоих игроков, повторное подключение и сохранность управления.'},
    {id: 'SAVE', title: 'Совместное сохранение', instruction: 'На тестовых сохранениях проверьте F5, периодическое сохранение, режим без совместного F5 и ротацию пула. Проверьте фактическое наличие сохранений у обоих.'},
    {id: 'RELOAD', title: 'Загрузка и F9', instruction: 'Загрузите быстрое сохранение каждого игрока по очереди. Проверьте сохранение соединения, восстановление мира и отсутствие вылета.'},
    {id: 'NPC', title: 'NPC и бой', instruction: 'Посетите обычную ячейку с врагами, затем смените ячейку и вернитесь. Сравните NPC, здоровье, бой, смерть, позы и управление у обоих.'},
    {id: 'CRIME_BRAWL', title: 'Преступления и драки', instruction: 'На тестовой копии ESS проверьте замеченную и незамеченную кражу каждым игроком, реакцию стражи, преследование и штраф только виновного; затем штатную драку, её завершение и награду.'},
    {id: 'FOLLOWER', title: 'Спутники', instruction: 'Наймите спутника каждым по очереди. Проверьте занятость, команды, обмен, переходы между ячейками, увольнение и поведение после отключения владельца.'},
    {id: 'QUEST', title: 'Квесты и награды', instruction: 'Продвиньте общий квест, проверьте доступность цели у обоих, обычную награду, единственный экземпляр уникальной награды, прохождение местного барьера и разные цели radiant-квеста. Не сравнивайте стадии механически.'},
    {id: 'PERSONAL_PROGRESS', title: 'Личный прогресс', instruction: 'Проверьте независимый опыт, навыки, radiant-задания, штатное получение слов силы и душ драконов.'},
    {id: 'DIALOGUE_UI', title: 'Диалоги, маркер и интерфейс', instruction: 'Проверьте реплику только над напарником, смену текста и затухание, отключение маркера, переходы дверей, карту и колесо масштабирования, локализацию и возврат управления.'},
    {id: 'DROP', title: 'Выброс и подбор', instruction: 'Выбросьте обычный предмет и стек, пусть напарник подберёт часть и остаток; повторите в обратном направлении. Сравните количество, задержку и состояние после перехода ячейки.'},
    {id: 'WORLD', title: 'Общий мир', instruction: 'Проверьте двери, замки, сундуки, тела, торговцев, первый доступ, изменение и известное пустое содержимое. После смены ячейки и загрузки проверьте сохранность имущества без принудительного reset.'},
    {id: 'TRADE', title: 'Обмен', instruction: 'Откройте штатный обмен, передайте часть стека в обе стороны, оставьте остаток и закройте меню. Проверьте появление, получение, возврат остатков и на тестовых ESS — обрыв соединения.'},
    {id: 'RESCUE', title: 'Нокдаун и лечение', instruction: 'На тестовых ESS проверьте падение, меню лечения с HP-предметами, фактический расход и эффект, подъём и автоматическое восстановление после выхода из боя (10 секунд, 20% HP).'},
    {id: 'HOME', title: 'Недвижимость и строительство', instruction: 'На тестовых ESS проверьте приобретение и мебель, назначение управляющего, жильцов, трофеи, общий запас брёвен, личные материалы, блокировку станков и прерванную постройку.'},
    {id: 'PERSONAL', title: 'Личное хранилище и аренда', instruction: 'Назначьте общий сундук личным без очистки имущества. Проверьте личный запас, снятие назначения, возврат общего доступа, аренду кровати и сохранность личного запаса.'},
    {id: 'TRAVEL', title: 'Повозка и быстрое перемещение', instruction: 'Лидер совершает поездку и быстрое перемещение. Проверьте приглашение, согласие/отказ, место прибытия напарника; повторите после передачи лидерства.'},
    {id: 'SCRIPTED_TRAVEL', title: 'Сценарные перемещения', instruction: 'Проверьте предусмотренный общий сюжетный переход и отдельный личный переход (например, Астрид). Запишите квест и наблюдаемый результат.'},
    {id: 'TIME', title: 'Сон и ожидание', instruction: 'Проверьте согласованное изменение даты/времени, сон и ожидание обоих, личные бонусы и настройку синхронизации.'},
    {id: 'PERF', title: 'Отзывчивость', instruction: 'Сравните обычную игру и активную запись на обоих ПК. При заметных фризах отметьте проблему, действие и примерную задержку; не ориентируйтесь только на FPS.'},
  ];
  get diagnosticsStatus() { return this.client.diagnosticsStatus; }
  scenarioInstruction(id: string): string {
    return this.diagnosticScenarios.find(s => s.id === id)?.instruction ?? '';
  }
  diagnosticsAction(action: number): void {
    skyrimtogether.diagnosticsAction(action, action === 3 ? this.diagnosticNote : action === 4 ? this.selectedScenario : '');
    if (action === 3) this.diagnosticNote = '';
  }
  ngOnInit(): void {
    this.diagnosticsAction(0);
    this.isVersionOutdated = this.isGameVersionOutdated();
  }

  close() {
    this.done.next();
    this.sound.play(Sound.Ok);
  }

  private getVersionTagList(): Promise<Tag[]> {
    return lastValueFrom(this.http.get<Tag[]>(`${environment.githubUrl}`));
  }

  async isGameVersionOutdated(): Promise<boolean> {
    let usedVersion = this.client.getVersion();

    const tags = await this.getVersionTagList();
    const usedVersionIndex = tags.findIndex(tag => tag.name === usedVersion);

    return usedVersionIndex > 0 || usedVersionIndex === -1;
  }

  @HostListener('window:keydown.escape', ['$event'])
  // @ts-ignore
  private activate(event: KeyboardEvent): void {
    this.close();
    event.stopPropagation();
    event.preventDefault();
  }
}
