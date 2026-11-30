#include "hnight/core.hpp"

#include <ftxui/component/app.hpp>
#include <ftxui/component/component.hpp>
#include <ftxui/component/component_options.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/component/mouse.hpp>
#include <ftxui/dom/elements.hpp>
#include <functional>
#include <set>
#include <sstream>
#include <unistd.h>

namespace hnight {
namespace {
struct OptimizationSwitch {
    bool applied = false;
    bool chosen = false;
    bool available = false;
    std::string unavailable_reason;
};

ftxui::Element impact_badge(const std::string& label, const Impact& value) {
    using namespace ftxui;
    const auto shade = value.level == "high" ? Color::Red : value.level == "medium" ? Color::Yellow : Color::Green;
    return hbox({text(label + ": "), text(value.level) | color(shade), text("  ")});
}
} // namespace

int tui(Config config, fs::path config_path) {
    using namespace ftxui;
    auto app = App::Fullscreen();
    app.TrackMouse(true);
    const auto host = inspect_host();
    int tab = 0, selected = 0, log_selected = 0;
    std::vector<std::string> tabs{"Система", "Оптимизации", "Очистка", "systemd"};
    std::vector<std::string> entries;
    for (const auto& action : catalog()) entries.push_back(action.title);
    std::vector<OptimizationSwitch> switches(catalog().size());
    std::vector<Box> switch_boxes(catalog().size());
    Box action_list_box;
    std::string apply_label = "Применить (0)";
    std::string status = "Просмотр доступен без root. Изменения — после подтверждения.";
    std::string age = std::to_string(config.days), keep = std::to_string(config.keep_versions);
    bool system_scope = geteuid() == 0;
    bool modal_shown = false;
    std::vector<std::string> log_lines;
    std::function<void()> pending;
    std::map<std::string, Unit> units;

    auto changes = [&] {
        std::vector<std::size_t> result;
        for (std::size_t i = 0; i < switches.size(); ++i)
            if (switches[i].available && switches[i].chosen != switches[i].applied) result.push_back(i);
        return result;
    };
    auto update_count = [&] {
        apply_label = "Применить (" + std::to_string(changes().size()) + ")";
    };
    auto refresh = [&] {
        std::vector<std::string> names;
        for (const auto& action : catalog()) names.insert(names.end(), action.units.begin(), action.units.end());
        std::string inspection_error;
        try { units = inspect_units(names, run_command); }
        catch (const std::exception& error) { units.clear(); inspection_error = error.what(); }
        for (std::size_t i = 0; i < switches.size(); ++i) {
            auto& state = switches[i];
            const auto& action = catalog()[i];
            const bool edited = state.chosen != state.applied;
            std::error_code error;
            const auto snapshot = fs::symlink_status(Engine{}.state_dir / (action.id + ".state"), error);
            state.applied = fs::is_regular_file(snapshot);
            state.available = action.kind != Kind::Manual;
            state.unavailable_reason.clear();
            if (action.kind == Kind::Manual) state.unavailable_reason = "Справочная опция: автоматическое изменение недоступно.";
            else if (error && error != std::errc::no_such_file_or_directory)
                state.unavailable_reason = "Не удалось проверить сохранённое состояние. Запустите sudo hnight.";
            else if (fs::is_symlink(snapshot))
                state.unavailable_reason = "Файл состояния заменён ссылкой; проверьте его вручную.";
            else if (!state.applied && !action.units.empty()) {
                if (!inspection_error.empty()) state.unavailable_reason = "Не удалось прочитать состояние systemd.";
                else {
                    bool installed = false;
                    for (const auto& name : action.units) {
                        const auto found = units.find(name);
                        if (found != units.end() && found->second.load != "not-found") installed = true;
                    }
                    if (!installed) state.unavailable_reason = "Соответствующие службы не установлены.";
                }
            }
            if (!state.unavailable_reason.empty()) state.available = false;
            if (!edited || !state.available) state.chosen = state.applied;
        }
        update_count();
        status = "Список обновлён. " + (inspection_error.empty()
            ? std::string("Переключения выполнятся после «Применить».") : inspection_error);
    };
    refresh();
    auto display = [&](const std::string& text, std::function<void()> continuation = {}) {
        log_lines.clear();
        std::istringstream stream(text);
        std::string line;
        while (std::getline(stream, line)) log_lines.push_back(line.empty() ? " " : line);
        if (log_lines.empty()) log_lines.emplace_back("Готово.");
        pending = std::move(continuation);
        log_selected = 0;
        modal_shown = true;
    };
    auto guarded = [&](const std::function<void()>& function) {
        try { function(); } catch (const std::exception& error) { display(std::string("Ошибка: ") + error.what()); }
    };
    auto current_config = [&] {
        config.days = parse_number(age, 1, 3650, "days");
        config.keep_versions = parse_number(keep, 1, 100, "keep_versions");
        return config;
    };
    auto service_operation = [&](bool enable, bool apply) {
        Command command = enable ? Command{"systemctl", "enable", "--now", "hnight.service"} :
            Command{"systemctl", "disable", "--now", "hnight-clean.timer", "hnight.service"};
        if (!apply) return command_text(command);
        if (geteuid() != 0) throw std::runtime_error("Запустите sudo hnight для управления системной службой");
        if (enable) (void)load_config("/etc/hnight/hnight.conf", true);
        const auto result = run_command(command);
        if (result.code != 0) throw std::runtime_error(result.output);
        return std::string("Готово.\n") + result.output;
    };

    auto tabs_menu = Menu(&tabs, &tab, MenuOption::HorizontalAnimated());
    auto toggle = [&](std::size_t index) {
        auto& state = switches.at(index);
        if (!state.available) { status = state.unavailable_reason; return; }
        state.chosen = !state.chosen;
        update_count();
        status = "Не применено: " + std::to_string(changes().size()) + ". Выберите остальные опции и нажмите «Применить».";
    };
    MenuOption action_option;
    action_option.on_enter = [&] { toggle(static_cast<std::size_t>(selected)); };
    action_option.entries_option.transform = [&](const EntryState& entry) {
        const auto index = static_cast<std::size_t>(entry.index);
        const auto& state = switches.at(index);
        const bool changed = state.chosen != state.applied;
        Element label = text(entry.label) | flex;
        if (entry.active) label |= bold;
        if (!state.available) label |= dim;
        std::string switch_label = state.chosen ? "[ ВКЛ  ]" : "[ ВЫКЛ ]";
        Color shade = state.chosen ? Color::Green : Color::GrayLight;
        if (!state.available) { switch_label = catalog()[index].kind == Kind::Manual ? "[ СПРАВКА ]" : "[ НЕДОСТ. ]"; shade = Color::GrayDark; }
        auto control = text(switch_label) | color(shade) | reflect(switch_boxes[index]);
        if (entry.focused) control |= inverted;
        auto row = hbox({text(entry.active ? " › " : "   ") | color(Color::Cyan), label,
            text(changed ? " * " : "   ") | color(Color::Yellow), control, text(" ")});
        if (entry.focused) row |= focus;
        return row;
    };
    auto action_menu = Menu(&entries, &selected, action_option);
    auto selected_plan = [&](const std::vector<std::size_t>& indices) {
        std::string result = "Выбрано изменений: " + std::to_string(indices.size()) + "\n";
        for (const auto index : indices) {
            const auto& action = catalog()[index];
            result += "\n" + action.title + (switches[index].chosen ? " → ВКЛ\n" : " → ВЫКЛ (откат)\n");
            if (switches[index].chosen) result += plan_action(action, run_command);
            else result += describe(action) + "\nВосстановить прежние настройки из " +
                (Engine{}.state_dir / (action.id + ".state")).string() +
                ". Завершённые сеансы/задачи не восстанавливаются.\n";
        }
        return result;
    };
    auto action_button_style = ButtonOption::Ascii();
    action_button_style.transform = [](const EntryState& entry) {
        auto button = text(" [" + entry.label + "] ");
        if (entry.focused) button |= inverted;
        return button;
    };
    auto preview = Button("План", [&] { guarded([&] {
        const auto indices = changes();
        display(indices.empty() ? "Нет выбранных изменений. Переключите нужные тумблеры." : selected_plan(indices));
    }); }, action_button_style);
    auto apply = Button(&apply_label, [&] { guarded([&] {
        const auto indices = changes();
        if (indices.empty()) { status = "Нет выбранных изменений. Переключите нужные тумблеры."; return; }
        if (geteuid() != 0) { display("Для применения системных изменений запустите sudo hnight. Тумблеры ещё не применены."); return; }
        display(selected_plan(indices) + "\nПрименить выбранные изменения? При ошибке выполнение остановится; ранее завершённые изменения сохранятся.",
            [&, indices] {
                std::string result;
                for (const auto index : indices) {
                    const auto& action = catalog()[index];
                    try { result += switches[index].chosen ? Engine{}.apply(action) : Engine{}.undo(action); }
                    catch (const std::exception& error) {
                        result += "\nОшибка (" + action.title + "): " + error.what() +
                            "\nПрименение остановлено. Остальные выбранные изменения не выполнялись.\n";
                        break;
                    }
                }
                refresh();
                display(result);
            });
    }); }, action_button_style);
    auto reset = Button("Сбросить", [&] {
        for (auto& state : switches) state.chosen = state.applied;
        update_count();
        status = "Выбор сброшен. Применённые настройки сохранены.";
    }, action_button_style);
    auto details = Button("Подробнее", [&] { guarded([&] {
        display(plan_action(catalog().at(static_cast<std::size_t>(selected)), run_command));
    }); }, action_button_style);
    auto reload = Button("Обновить", refresh, action_button_style);
    int action_button_index = 0;
    auto action_buttons = Container::Horizontal({apply, preview, reset, details, reload}, &action_button_index);
    action_buttons |= CatchEvent([&](Event event) {
        if ((event == Event::TabReverse && action_button_index == 0) ||
            (event == Event::Tab && action_button_index == 4) || event == Event::ArrowUp) {
            action_menu->TakeFocus();
            return true;
        }
        return false;
    });
    action_menu |= CatchEvent([&](Event event) {
        if (event == Event::Tab) { apply->TakeFocus(); return true; }
        if (event == Event::TabReverse) { tabs_menu->TakeFocus(); return true; }
        if (event == Event::Character(' ')) { toggle(static_cast<std::size_t>(selected)); return true; }
        if (event.is_mouse() && event.mouse().button == Mouse::Left && event.mouse().motion == Mouse::Pressed &&
            action_list_box.Contain(event.mouse().x, event.mouse().y)) {
            for (std::size_t i = 0; i < switch_boxes.size(); ++i) {
                if (!switch_boxes[i].Contain(event.mouse().x, event.mouse().y)) continue;
                selected = static_cast<int>(i);
                action_menu->TakeFocus();
                toggle(i);
                return true;
            }
        }
        if (event == Event::ArrowLeft || event == Event::ArrowRight) {
            const auto index = static_cast<std::size_t>(selected);
            const bool desired = event == Event::ArrowRight;
            if (switches[index].chosen != desired) toggle(index);
            return true;
        }
        return false;
    });
    auto actions = Container::Vertical({action_menu, action_buttons});
    auto actions_page = Renderer(actions, [&] {
        const auto& action = catalog().at(static_cast<std::size_t>(selected));
        const auto& state = switches.at(static_cast<std::size_t>(selected));
        std::string current;
        std::set<std::string> counted;
        for (const auto& name : action.units) {
            const auto found = units.find(name);
            if (found == units.end() || found->second.load == "not-found" || !counted.insert(found->second.id).second) continue;
            const auto& unit = found->second;
            if (!current.empty()) current += "; ";
            current += unit.id + ": " + unit.active + (unit.memory ? " / " + format_bytes(unit.memory) : "");
        }
        auto summary = paragraph(state.available ? action.description : state.unavailable_reason);
        return vbox({
            text("ВКЛ — применить оптимизацию; ВЫКЛ — вернуть сохранённые настройки.") | dim,
            text("Пробел / Enter / клик — тумблер. * — не применено. Tab — кнопки.") | dim,
            separator(),
            action_menu->Render() | vscroll_indicator | frame | flex | reflect(action_list_box),
            separator(),
            hbox({text(action.id) | color(Color::Cyan), filler(),
                text(state.applied ? "Применено через hnight" : "Не применено через hnight") | dim}),
            summary | size(HEIGHT, LESS_THAN, 2),
            hbox({impact_badge("Производительность", action.performance), impact_badge("ОЗУ", action.ram),
                impact_badge("Диск", action.disk), impact_badge("UX", action.ux)}),
            paragraph(current.empty() ? action.warning : current) | dim | size(HEIGHT, LESS_THAN, 2),
            separator(), action_buttons->Render()
        });
    });

    auto age_input = Input(&age, "7");
    auto keep_input = Input(&keep, "3");
    auto scope = Checkbox("Системные кеши (нужен root); выключено = текущий пользователь", &system_scope);
    auto pacman = Checkbox("Pacman: возраст + сохранение N версий [Диск: high / UX: medium]", &config.pacman);
    auto journal = Checkbox("Архивные journal-логи [Диск: medium / UX: high: меньше истории]", &config.journal);
    auto coredumps = Checkbox("Coredump [Диск: high / UX: high: потеря диагностики]", &config.coredumps);
    auto thumbnails = Checkbox("Миниатюры [Диск: medium / UX: low: будут созданы снова]", &config.thumbnails);
    auto pip = Checkbox("pip cache [Диск: medium / UX: medium: повторная загрузка]", &config.pip);
    auto npm = Checkbox("npm cache [Диск: high / UX: medium: повторная загрузка]", &config.npm);
    auto mesa = Checkbox("Mesa shader cache [Диск: medium / UX: high: возможны статтеры]", &config.mesa_shader);
    auto clean_preview = Button("План очистки", [&] { guarded([&] { display(clean(current_config(), system_scope, false).text); }); });
    auto clean_apply = Button("Очистить", [&] { guarded([&] {
        const auto settings = current_config();
        const bool scope_value = system_scope;
        const auto report = clean(settings, scope_value, false);
        if (!report.ok) { display("План содержит ошибки; сначала устраните их.\n" + report.text); return; }
        display(report.text + "\nПодтвердить необратимое удаление старых файлов?",
            [&, settings, scope_value] { guarded([&] { display(clean(settings, scope_value, true).text); }); });
    }); });
    auto save = Button("Сохранить конфиг", [&] { guarded([&] {
        save_config(config_path, current_config());
        status = "Сохранено: " + config_path.string();
    }); });
    auto clean_buttons = Container::Horizontal({clean_preview, clean_apply, save});
    auto cleanup = Container::Vertical({age_input, keep_input, scope, pacman, journal, coredumps, thumbnails, pip, npm, mesa, clean_buttons});
    auto cleanup_page = Renderer(cleanup, [&] {
        return vbox({
            paragraph("Очищаются обычные файлы строго старше заданного возраста по mtime. Симлинки, hardlink, lock/part и чужие mountpoints пропускаются."),
            hbox({text("Дней (1..3650): "), age_input->Render() | size(WIDTH, EQUAL, 8),
                  text("  Версий pacman (1..100): "), keep_input->Render() | size(WIDTH, EQUAL, 8)}),
            separator(), scope->Render(), pacman->Render(), journal->Render(), coredumps->Render(),
            thumbnails->Render(), pip->Render(), npm->Render(), mesa->Render(), separator(),
            paragraph("CPU: low — очистка даёт фоновую I/O-нагрузку; ОЗУ: low — RAM не «освобождается». Выигрыш — дисковое место. Закройте приложения, использующие выбранный кеш."),
            paragraph("Служба читает /etc/hnight/hnight.conf и очищает только системные данные. Пользовательские кеши очищаются без sudo."),
            text("Конфиг интерфейса: " + config_path.string()) | dim,
            filler(), clean_buttons->Render()
        }) | yframe;
    });

    auto enable_service = Button("Включить при загрузке", [&] { guarded([&] {
        const auto plan = service_operation(true, false);
        display(plan + "\nСейчас и при каждом запуске службы выполняется системная очистка по /etc/hnight/hnight.conf.\n"
            "Сначала сохраните и проверьте этот конфиг. Удаление старых файлов необратимо.",
            [&] { guarded([&] { display(service_operation(true, true)); }); });
    }); });
    auto disable_service = Button("Отключить очистку", [&] { guarded([&] {
        display(service_operation(false, false),
            [&] { guarded([&] { display(service_operation(false, true)); }); });
    }); });
    auto service_status = Button("Состояние", [&] { guarded([&] {
        display(run_command({"systemctl", "status", "--no-pager", "hnight.service", "hnight-clean.timer"}).output);
    }); });
    auto services = Container::Vertical({enable_service, disable_service, service_status});
    auto service_page = Renderer(services, [&] {
        return vbox({
            text("Очистка при загрузке") | bold,
            paragraph("hnight.service — oneshot: завершает очистку и выходит, постоянно в ОЗУ не остаётся."),
            paragraph("Порог по умолчанию 7 дней, меняется на вкладке «Очистка» или в /etc/hnight/hnight.conf."),
            paragraph("Установка: ./install.sh. Опция --enable-service сразу включает службу."),
            paragraph("Дополнительно: sudo systemctl enable --now hnight-clean.timer — ежедневный запуск."),
            separator(), enable_service->Render(), disable_service->Render(), service_status->Render(),
            separator(), paragraph("Impact — CPU: low (фоновая очистка), ОЗУ: low (только на время запуска), Диск: high (зависит от кешей), UX: medium (может потребоваться повторная загрузка пакетов)."),
            paragraph("Пакет pacman-contrib предоставляет paccache. Настройки служб и sysctl при загрузке не меняются.")
        });
    });
    auto system_page = Renderer([&] {
        std::istringstream lines(host_report(host));
        Elements elements;
        std::string line;
        while (std::getline(lines, line)) elements.push_back(paragraph(line));
        elements.push_back(separator());
        elements.push_back(paragraph("low / medium / high — величина возможного эффекта. Направление и цена указаны в описании. Экономия памяти — текущий cgroup MemoryCurrent; дочерние cgroup могут пересекаться."));
        elements.push_back(paragraph("Arch и производные — основная цель. Debian/Ubuntu/Mint обнаруживаются, полноценная поддержка пакетных кешей запланирована."));
        elements.push_back(paragraph("Tab — переход между элементами, стрелки — выбор, Enter — действие, Esc — закрыть окно, q — выход вне полей ввода."));
        return vbox(std::move(elements)) | yframe;
    });
    auto pages = Container::Tab({system_page, actions_page, cleanup_page, service_page}, &tab);
    tabs_menu |= CatchEvent([&](Event event) {
        if (tab != 0 && (event == Event::Tab || event == Event::Return || event == Event::ArrowDown)) {
            pages->TakeFocus();
            return true;
        }
        return false;
    });
    auto root = Container::Vertical({tabs_menu, pages});
    auto root_view = Renderer(root, [&] {
        return vbox({
            hbox({text(" hnight " HNIGHT_VERSION) | bold | color(Color::Cyan),
                  filler(), text(geteuid() == 0 ? "root: изменения доступны " : "пользователь: системные изменения требуют sudo ") | dim}),
            tabs_menu->Render(), pages->Render() | flex,
            separator(), paragraph(status) | dim
        }) | border;
    });
    MenuOption log_option;
    log_option.entries_option.transform = [](const EntryState& state) {
        Element element = paragraph(state.label);
        if (state.focused) element = element | focus | inverted;
        return element;
    };
    auto log_menu = Menu(&log_lines, &log_selected, log_option);
    auto commit = Button("Подтвердить", [&] {
        auto operation = std::move(pending);
        pending = {};
        modal_shown = false;
        if (operation) operation();
    });
    auto close = Button("Закрыть", [&] { pending = {}; modal_shown = false; });
    auto modal_buttons = Container::Horizontal({Maybe(commit, [&] { return static_cast<bool>(pending); }), close});
    log_menu |= CatchEvent([&](Event event) {
        if (event == Event::Tab) { modal_buttons->TakeFocus(); return true; }
        return false;
    });
    auto dialog = Container::Vertical({log_menu, modal_buttons});
    auto dialog_view = Renderer(dialog, [&] {
        return vbox({
            text(pending ? "Проверка плана и подтверждение" : "Результат / план") | bold,
            separator(), log_menu->Render() | vscroll_indicator | frame | flex,
            separator(), modal_buttons->Render()
        }) | size(WIDTH, LESS_THAN, 110) | size(HEIGHT, LESS_THAN, 32) | border;
    });
    root_view |= Modal(dialog_view, &modal_shown);
    root_view |= CatchEvent([&](Event event) {
        if (event == Event::Escape && modal_shown) { modal_shown = false; pending = {}; return true; }
        if (event == Event::Escape) { tabs_menu->TakeFocus(); return true; }
        if (event == Event::Character('q') && !modal_shown && tab != 2) { app.Exit(); return true; }
        return false;
    });
    app.Loop(root_view);
    return 0;
}
} // namespace hnight
