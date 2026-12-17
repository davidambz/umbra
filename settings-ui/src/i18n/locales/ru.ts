import type { Strings } from "../strings";

// Machine/AI-translated, not reviewed by a native speaker — flag for
// native-speaker review before shipping, per #95's implementation notes.
// Pluralization is simplified to a 2-way (1 vs. everything else) split
// rather than Russian's full 1/few/many grammatical plural rules.
export const ru: Strings = {
  common: {
    cancel: "Отмена",
    save: "Сохранить",
    saving: "Сохранение…",
    delete: "Удалить",
  },
  wallpaperType: {
    video: "Видео",
    image: "Изображение",
    web: "Веб",
  },
  app: {
    loading: "Загрузка…",
    loadError: "Не удалось загрузить настройки Umbra. Попробуйте снова открыть это окно.",
    tablistAriaLabel: "Разделы настроек",
    tabWallpapers: "Обои",
    tabSettings: "Настройки",
  },
  monitorGrid: {
    empty: "Мониторы не обнаружены. Переподключите монитор, чтобы назначить обои.",
    displayLabel: (displayIndex) => `Монитор ${displayIndex}`,
  },
  monitorCard: {
    noWallpaper: "Без обоев",
    unknownWallpaper: "Неизвестные обои",
    // "обои" (wallpaper) has no true singular — it's a pluralia tantum noun
    // — and Russian numeral agreement needs a one/few/many split (2-4 take
    // a different form than 5+) that a 2-way count check can't produce
    // correctly either way. Using the invariant genitive plural for every
    // count is the simplification, not "count === 1 ? singular : plural".
    playlistSummary: (count) => `Плейлист · ${count} обоев`,
  },
  wallpaperLibrary: {
    heading: "Библиотека",
    addButton: "+ Добавить обои",
    empty: "Пока ничего не импортировано — добавьте видео, изображение или веб-проект, чтобы назначить его монитору.",
  },
  wallpaperCard: {
    quickAssignHint: "Дважды щёлкните, чтобы назначить эти обои",
    quickAssignAriaLabel: (title) => `Назначить ${title}`,
    deleteAriaLabel: (title) => `Удалить ${title}`,
    deleteTitle: "Удалить",
    confirmDeleteTitle: (title) => `Удалить «${title}»?`,
    confirmDeleteBody: "Это навсегда удалит импортированный файл. Это действие нельзя отменить.",
    confirmDeleteAssignedWarning: (displays) =>
      `Сейчас назначено на ${displays} — удаление очистит это назначение.`,
    disconnectedDisplay: "отключённый монитор",
  },
  assignDialog: {
    monitorFieldLabel: "Назначить на",
    primaryTag: "Основной",
    modeFieldAriaLabel: "Режим назначения",
    modeNone: "Нет",
    modeSingle: "Одни обои",
    modePlaylist: "Плейлист",
    emptyLibraryHint: "Сначала добавьте обои в библиотеку, затем назначьте их здесь.",
    wallpaperFieldLabel: "Обои",
    fpsCapLabel: "Ограничение FPS",
    volumeLabel: "Громкость",
    mute: "Выключить звук",
    unmute: "Включить звук",
    playbackSpeedLabel: "Скорость воспроизведения",
    playbackSpeedResetHint: "Тяните влево, чтобы замедлить, вправо — чтобы ускорить. Двойной щелчок возвращает 1x.",
    saveError: "Не удалось сохранить — проверьте подключение и попробуйте снова.",
  },
  wallpaperSelect: {
    placeholder: "Выберите обои",
  },
  playlistEditor: {
    rotationOrder: "Порядок ротации",
    rotationEmptyHint: "Выберите ниже хотя бы одни обои, чтобы составить ротацию.",
    moveEarlier: "Переместить раньше",
    moveLater: "Переместить позже",
    removeFromRotation: (title) => `Убрать ${title} из ротации`,
    availableWallpapers: "Доступные обои",
    changeEvery: "Менять каждые",
    minutes: "минут",
    order: "Порядок",
    sequential: "По порядку",
    shuffle: "Случайно",
    unknownWallpaper: "Неизвестные обои",
  },
  addWallpaperDialog: {
    title: "Добавить обои",
    chooseFileAndImport: "Выбрать файл и импортировать",
    importing: "Импорт…",
    titleFieldLabel: "Название",
    titlePlaceholder: "например, Nebula Drift",
    typeFieldLabel: "Тип",
    typeHintVideo: "Файл mp4 или webm",
    typeHintImage: "gif, apng или статичное изображение",
    typeHintWeb: "Папка или .zip с index.html",
    note: "Кнопка «Выбрать файл и импортировать» открывает выбор файла и копирует содержимое в собственную библиотеку Umbra — исходный файл не перемещается и не изменяется.",
    cancelledMessage: "Импорт не завершён — файл не был выбран.",
    genericFailedMessage: "Не удалось импортировать.",
  },
  settingsPanel: {
    appearanceHeading: "Внешний вид",
    displayHeading: "Экран",
    startupHeading: "Запуск и питание",
    themeLabel: "Тема",
    themeDescription: "По умолчанию следует теме Windows — закрепите, чтобы всегда использовать одну тему",
    themeSystem: "Системная",
    themeLight: "Светлая",
    themeDark: "Тёмная",
    languageLabel: "Язык",
    languageDescription: "По умолчанию следует языку Windows — закрепите, чтобы всегда использовать один язык",
    languageSystem: "Системный",
    syncLockScreenLabel: "Использовать как фон экрана блокировки",
    syncLockScreenDescription: "Показывает снимок обоев основного монитора на экране блокировки",
    syncMonitorsLabel: "Синхронизировать мониторы",
    syncMonitorsDescription: "Одни и те же обои на всех мониторах — назначение на один назначает на все",
    launchOnStartupLabel: "Запускать при входе в систему",
    launchOnStartupDescription: "Автоматически запускает Umbra при входе в Windows",
    pauseOnFullscreenLabel: "Пауза, когда приложение в полноэкранном режиме",
    pauseOnFullscreenDescription: "Освобождает GPU/CPU, пока игра или видео развёрнуты на весь экран",
    pauseOnBatteryLabel: "Пауза при питании от батареи",
    pauseOnBatteryDescription: "Останавливает рендеринг обоев при отключении от сети",
    pauseOnBatterySaverLabel: "Пауза в режиме энергосбережения",
    pauseOnBatterySaverDescription:
      "Останавливает рендеринг (вместо снижения fps), когда включается режим энергосбережения Windows",
    reducedFpsCapLabel: "Сниженный fps в режиме энергосбережения",
    reducedFpsCapDescription:
      "Частота кадров при включённом режиме энергосбережения, если выше не включена «Пауза в режиме энергосбережения»",
    pauseBelowBatteryPercentLabel: "Пауза при заряде батареи ниже указанного",
    pauseBelowBatteryPercentDescription: "Останавливает рендеринг, когда заряд батареи падает до этого уровня или ниже",
  },
  dialog: {
    closeAriaLabel: "Закрыть",
  },
  updates: {
    heading: "Обновления",
    currentVersion: (version) => `У вас версия ${version}`,
    checkButton: "Проверить обновления",
    checking: "Проверка обновлений…",
    upToDate: "У вас последняя версия.",
    updateAvailable: (version) => `Доступно обновление: v${version}`,
    updateButton: "Обновить и перезапустить",
    installing: "Загрузка и установка обновления — Umbra перезапустится автоматически.",
    checkFailed: "Не удалось проверить обновления — проверьте подключение и попробуйте снова.",
  },
};
