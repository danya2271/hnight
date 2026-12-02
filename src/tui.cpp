#include "hnight/core.hpp"

#include <ftxui/component/app.hpp>
#include <ftxui/component/animation.hpp>
#include <ftxui/component/component.hpp>
#include <ftxui/component/component_options.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/component/mouse.hpp>
#include <ftxui/dom/elements.hpp>
#include <algorithm>
#include <atomic>
#include <functional>
#include <numeric>
#include <set>
#include <sstream>
#include <thread>
#include <unistd.h>

namespace hnight {
namespace {
struct OptimizationSwitch {
    bool applied = false;
    bool chosen = false;
    bool available = false;
    std::string unavailable_reason;
};

class ProgressClock final : public ftxui::ComponentBase {
public:
    explicit ProgressClock(const bool* running) : running_(running) {}
    std::size_t frame() const { return frame_; }

private:
    ftxui::Element OnRender() override { return ftxui::emptyElement(); }
    void OnAnimation(ftxui::animation::Params&) override {
        if (!*running_) return;
        if (++ticks_ % 5 == 0) ++frame_;
        ftxui::animation::RequestAnimationFrame();
    }

    const bool* running_;
    std::size_t frame_ = 0;
    unsigned ticks_ = 0;
};

ftxui::Element impact_badge(const std::string& label, const Impact& value) {
    using namespace ftxui;
    const auto shade = value.level == "high" ? Color::Red : value.level == "medium" ? Color::Yellow : Color::Green;
    return hbox({text(label + ": "), text(value.level) | color(shade), text("  ")});
}
} // namespace

int tui(Config config, fs::path config_path, BatchExecutor executor) {
    using namespace ftxui;
    auto app = App::Fullscreen();
    app.TrackMouse(true);
    app.ForceHandleCtrlC(false);
    const auto host = inspect_host();
    auto options = catalog();
    int tab = 0, selected = 0, log_selected = 0;
    std::vector<std::string> tabs{"Система", "Оптимизации", "Очистка", "systemd"};
    std::vector<std::string> entries;
    for (const auto& action : options) entries.push_back(action.title);
    std::vector<std::size_t> visible(options.size());
    std::iota(visible.begin(), visible.end(), 0);
    std::vector<std::string> categories{"Все"};
    categories.insert(categories.end(), action_categories().begin(), action_categories().end());
    std::vector<std::string> category_labels;
    for (const auto& name : categories) {
        const auto count = name == "Все" ? options.size() :
            static_cast<std::size_t>(std::count_if(options.begin(), options.end(),
                [&](const Action& action) { return action.category == name; }));
        category_labels.push_back(name + " (" + std::to_string(count) + ")");
    }
    int category = 0;
    int category_cursor = 0;
    bool category_open = false;
    bool editor_open = false, profile_open = false;
    std::vector<Parameter> editor_specs;
    std::vector<std::string> editor_values;
    std::vector<Component> editor_inputs;
    std::size_t editor_index = 0;
    bool editor_persistent = false;
    std::string editor_error, editor_current;
    auto editor_fields = Container::Vertical({});
    std::function<void()> open_editor, open_profiles;
    std::string category_label = category_labels.front();
    std::string query;
    bool only_available = false;
    std::vector<OptimizationSwitch> switches(options.size());
    std::vector<Box> switch_boxes(options.size());
    Box action_list_box;
    std::string apply_label = "Применить (0)";
    std::string status = "Просмотр доступен без root. Изменения — после подтверждения.";
    std::string age = std::to_string(config.days), keep = std::to_string(config.keep_versions);
    bool system_scope = geteuid() == 0;
    bool modal_shown = false;
    std::vector<std::string> log_lines;
    std::function<void()> pending;
    std::map<std::string, Unit> units;
    bool progress_shown = false, batch_running = false;
    int progress_selected = 0;
    std::vector<BatchStep> batch_steps;
    std::vector<std::string> batch_titles;
    std::atomic<bool> stop_batch{false};
    std::jthread batch_worker;
    auto index_of_selection = [&] { return visible.empty() ? std::size_t{0} : visible.at(static_cast<std::size_t>(selected)); };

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
        for (const auto& action : options) if (!action.user_scope) names.insert(names.end(), action.units.begin(), action.units.end());
        std::string inspection_error;
        try { units = inspect_units(names, run_command); }
        catch (const std::exception& error) { units.clear(); inspection_error = error.what(); }
        for (std::size_t i = 0; i < switches.size(); ++i) {
            auto& state = switches[i];
            auto& action = options[i];
            const bool edited = state.chosen != state.applied;
            std::error_code error;
            const auto snapshot = fs::symlink_status(engine_for(action).state_dir / (action.id + ".state"), error);
            if (executor && error == std::errc::permission_denied) error.clear(); // Isolated UI driver never mutates the host.
            state.applied = fs::is_regular_file(snapshot);
            std::error_code recipe_error;
            if (action.kind == Kind::Sysfs) {
                const auto recipe = fs::symlink_status(persistent_path(action, engine_for(action)), recipe_error);
                if (executor && recipe_error == std::errc::permission_denied) recipe_error.clear();
                state.applied = state.applied || fs::is_regular_file(recipe) || fs::is_symlink(recipe);
            }
            state.available = action.kind != Kind::Manual;
            state.unavailable_reason.clear();
            if (state.applied) {
                try { action = saved_action(action, engine_for(action)); }
                catch (const std::exception& failure) { state.unavailable_reason = failure.what(); }
            }
            if (action.kind == Kind::Manual) state.unavailable_reason = "Справочная опция: автоматическое изменение недоступно.";
            else if (action.user_scope && geteuid() == 0)
                state.unavailable_reason = "Настройка владельца сеанса: запустите hnight без sudo.";
            else if (error && error != std::errc::no_such_file_or_directory)
                state.unavailable_reason = "Не удалось проверить сохранённое состояние. Запустите sudo hnight.";
            else if (recipe_error && recipe_error != std::errc::no_such_file_or_directory)
                state.unavailable_reason = "Не удалось проверить постоянный профиль.";
            else if (fs::is_symlink(snapshot))
                state.unavailable_reason = "Файл состояния заменён ссылкой; проверьте его вручную.";
            else if (extended_kind(action.kind) || action.kind == Kind::Sysctl) {
                if (!state.applied) state.unavailable_reason = tweak_unavailable(action, engine_for(action));
            } else if (!state.applied && !action.units.empty()) {
                if (!inspection_error.empty()) state.unavailable_reason = "Не удалось прочитать состояние systemd.";
                else {
                    bool installed = false;
                    for (const auto& name : action.units) {
                        const auto found = units.find(name);
                        if (found != units.end() && found->second.load != "not-found") installed = true;
                    }
                    if (!installed && action.id == "enable-irqbalance") {
                        try { (void)irqbalance_install_command(); }
                        catch (const std::exception& error) { state.unavailable_reason = error.what(); }
                    } else if (!installed) state.unavailable_reason = "Соответствующие службы не установлены.";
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
    auto filter = [&] {
        const auto previous = visible.empty() ? std::size_t{0} : index_of_selection();
        visible.clear(); entries.clear();
        for (const auto& group : action_categories()) {
            if (category != 0 && group != categories[static_cast<std::size_t>(category)]) continue;
            for (std::size_t i = 0; i < options.size(); ++i) {
                const auto& action = options[i];
                if (action.category != group) continue;
                if (only_available && !switches[i].available) continue;
                if (!query.empty() && (action.title + " " + action.id + " " + action.description).find(query) == std::string::npos) continue;
                visible.push_back(i); entries.push_back(action.title);
            }
        }
        const auto found = std::find(visible.begin(), visible.end(), previous);
        selected = found == visible.end() ? 0 : static_cast<int>(found - visible.begin());
        if (visible.empty()) entries.emplace_back("Нет подходящих опций");
        category_label = category_labels.at(static_cast<std::size_t>(category));
    };
    filter();
    selected = 0;
    std::function<void(const std::vector<std::size_t>&)> begin_batch;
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
        if (state.chosen && !options[index].conflict_group.empty()) {
            for (std::size_t i = 0; i < switches.size(); ++i)
                if (i != index && options[i].conflict_group == options[index].conflict_group) switches[i].chosen = false;
        }
        update_count();
        status = "Не применено: " + std::to_string(changes().size()) + ". Выберите остальные опции и нажмите «Применить».";
    };
    MenuOption action_option;
    action_option.entries_option.transform = [&](const EntryState& entry) {
        if (visible.empty()) return text("  Нет подходящих опций") | dim;
        const auto index = visible.at(static_cast<std::size_t>(entry.index));
        const auto& state = switches.at(index);
        const bool changed = state.chosen != state.applied;
        Element label = text(entry.label) | flex;
        if (entry.active) label |= bold;
        if (!state.available) label |= dim;
        std::string switch_label = state.chosen ? "[ ВКЛ  ]" : "[ ВЫКЛ ]";
        Color shade = state.chosen ? Color::Green : Color::GrayLight;
        if (!state.available) { switch_label = options[index].kind == Kind::Manual ? "[ СПРАВКА ]" : "[ НЕДОСТ. ]"; shade = Color::GrayDark; }
        auto control = text(switch_label) | color(shade) | reflect(switch_boxes[index]);
        if (entry.focused) control |= inverted;
        auto row = hbox({text(entry.active ? " › " : "   ") | color(Color::Cyan), label,
            text(changed ? " * " : "   ") | color(Color::Yellow), control, text(" ")});
        if (entry.focused) row |= focus;
        if (category == 0 && (entry.index == 0 ||
            options[visible[static_cast<std::size_t>(entry.index - 1)]].category != options[index].category))
            return vbox({text(" " + options[index].category) | bold | color(Color::Cyan), row});
        return row;
    };
    auto action_menu = Menu(&entries, &selected, action_option);
    auto selected_plan = [&](const std::vector<std::size_t>& indices) {
        std::string result = "Выбрано изменений: " + std::to_string(indices.size()) + "\n";
        for (const auto index : indices) {
            const auto& action = options[index];
            result += "\n" + action.title + (switches[index].chosen ? " → ВКЛ\n" : " → ВЫКЛ (откат)\n");
            if (switches[index].chosen) result += describe(action);
            else result += describe(action) + "\nВосстановить прежние настройки из " +
                (engine_for(action).state_dir / (action.id + ".state")).string() +
                ". Завершённые сеансы/задачи не восстанавливаются.\n";
            if (switches[index].chosen && !action.units.empty()) {
                try { result += availability(action, run_command); }
                catch (const std::exception& error) { result += std::string("Состояние служб недоступно: ") + error.what() + '\n'; }
            }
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
        std::string summary = "Изменений: " + std::to_string(indices.size()) + "\n\n";
        for (const auto index : indices) {
            summary += std::string(switches[index].chosen ? "ВКЛ  " : "ОТКАТ  ") + options[index].title +
                "\n" + options[index].ux.description + '\n' + parameter_report(options[index]);
            if (!options[index].units.empty()) {
                try { summary += availability(options[index], run_command); }
                catch (const std::exception& error) { summary += std::string("Состояние служб недоступно: ") + error.what() + '\n'; }
            }
        }
        display(summary + "\nПосле подтверждения откроется очередь выполнения. Ошибка одного действия не мешает применению остальных.",
            [&, indices] { begin_batch(indices); });
    }); }, action_button_style);
    auto reset = Button("Сбросить", [&] {
        for (auto& state : switches) state.chosen = state.applied;
        update_count();
        status = "Выбор сброшен. Применённые настройки сохранены.";
    }, action_button_style);
    auto details = Button("Подробнее", [&] { guarded([&] {
        if (!visible.empty()) display(plan_action(options.at(index_of_selection()), run_command));
    }); }, action_button_style);
    auto reload = Button("Обновить", [&] { refresh(); filter(); }, action_button_style);
    auto configure = Button("Настроить", [&] { if (open_editor) open_editor(); }, action_button_style);
    auto profile_button = Button("Профили", [&] { if (open_profiles) open_profiles(); }, action_button_style);
    int action_button_index = 0;
    auto action_buttons = Container::Horizontal({apply, preview, reset, details, reload, configure, profile_button}, &action_button_index);
    Component search;
    Component category_menu;
    action_buttons |= CatchEvent([&](Event event) {
        if ((event == Event::TabReverse && action_button_index == 0) ||
            (event == Event::Tab && action_button_index == 6) || event == Event::ArrowUp) {
            action_menu->TakeFocus();
            return true;
        }
        return false;
    });
    action_menu |= CatchEvent([&](Event event) {
        if (event == Event::Character('e')) { open_editor(); return true; }
        if (event == Event::Character('p')) { open_profiles(); return true; }
        if (event == Event::Character('/')) { search->TakeFocus(); return true; }
        if (event == Event::Character('c') || event == Event::Character("с")) {
            category_menu->TakeFocus(); return true;
        }
        if (event == Event::Tab) { apply->TakeFocus(); return true; }
        if (event == Event::TabReverse) { tabs_menu->TakeFocus(); return true; }
        if (event == Event::Character(' ') || event == Event::Return) {
            if (!visible.empty()) toggle(index_of_selection());
            return true;
        }
        if (event.is_mouse() && event.mouse().button == Mouse::Left && event.mouse().motion == Mouse::Pressed &&
            action_list_box.Contain(event.mouse().x, event.mouse().y)) {
            for (std::size_t row = 0; row < visible.size(); ++row) {
                const auto i = visible[row];
                if (!switch_boxes[i].Contain(event.mouse().x, event.mouse().y)) continue;
                selected = static_cast<int>(row);
                action_menu->TakeFocus();
                toggle(i);
                return true;
            }
        }
        if (event == Event::ArrowLeft || event == Event::ArrowRight) {
            if (visible.empty()) return true;
            const auto index = index_of_selection();
            const bool desired = event == Event::ArrowRight;
            if (switches[index].chosen != desired) toggle(index);
            return true;
        }
        return false;
    });
    auto category_choices = Menu(&category_labels, &category_cursor);
    auto choose_category = [&] {
        category = category_cursor;
        filter();
        category_open = false;
        action_menu->TakeFocus();
    };
    category_choices |= CatchEvent([&](Event event) {
        if (event == Event::Return || event == Event::Character(' ')) { choose_category(); return true; }
        return false;
    });
    category_menu = Button(&category_label, [&] {
        category_cursor = category;
        category_open = true;
        category_choices->TakeFocus();
    }, action_button_style);
    category_menu |= CatchEvent([&](Event event) {
        if (event == Event::Tab || (!category_open && event == Event::ArrowDown)) {
            category_open = false; filter(); action_menu->TakeFocus(); return true;
        }
        return false;
    });
    InputOption search_option;
    search_option.on_change = filter;
    search = Input(&query, "название или id", search_option);
    search |= CatchEvent([&](Event event) {
        if (event == Event::Return || event == Event::ArrowDown) { filter(); action_menu->TakeFocus(); return true; }
        return false;
    });
    CheckboxOption available_option;
    available_option.on_change = filter;
    auto available_only = Checkbox("Только доступные", &only_available, available_option);
    available_only |= CatchEvent([&](Event event) {
        if (event == Event::Return || event == Event::Character(' ')) { only_available = !only_available; filter(); return true; }
        return false;
    });
    auto actions = Container::Vertical({category_menu, search, available_only, action_menu, action_buttons});
    auto actions_page = Renderer(actions, [&] {
        const auto& action = options.at(index_of_selection());
        const auto& state = switches.at(index_of_selection());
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
        auto action_info = visible.empty() ? paragraph("Измените строку поиска или категорию.") : vbox({
            hbox({text(action.id) | color(Color::Cyan), filler(),
                text(state.applied ? "Применено через hnight" : "Не применено через hnight") | dim}),
            summary | size(HEIGHT, LESS_THAN, 2),
            hbox({impact_badge("Производительность", action.performance), impact_badge("ОЗУ", action.ram),
                impact_badge("Диск", action.disk), impact_badge("UX", action.ux)}),
            paragraph(current.empty() ? action.warning : current) | dim | size(HEIGHT, LESS_THAN, 2)
        });
        return vbox({
            hbox({text("Категория: "), category_menu->Render() | flex,
                text("Показано: " + std::to_string(visible.size())) | dim}),
            hbox({text("Поиск: "), search->Render() | flex, text("  "), available_only->Render()}),
            text("ВКЛ — применить оптимизацию; ВЫКЛ — вернуть сохранённые настройки.") | dim,
            text("Пробел — тумблер. e — настроить. p — профили. c — категории. / — поиск.") | dim,
            separator(),
            action_menu->Render() | vscroll_indicator | frame | flex | reflect(action_list_box),
            separator(),
            action_info,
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
            paragraph("hnight-tweaks.service отдельно повторяет только сохранённые аппаратные настройки при загрузке.")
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
            if (tab == 1) action_menu->TakeFocus(); else pages->TakeFocus();
            return true;
        }
        return false;
    });
    auto progress_clock = Make<ProgressClock>(&batch_running);
    auto root = Container::Vertical({tabs_menu, pages, progress_clock});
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
    MenuOption progress_option;
    progress_option.entries_option.transform = [&](const EntryState& entry) {
        const auto& step = batch_steps.at(static_cast<std::size_t>(entry.index));
        std::string marker = "○";
        Color shade = Color::GrayLight;
        if (step.status == StepStatus::Running) { marker = "▶"; shade = Color::Cyan; }
        if (step.status == StepStatus::Done) { marker = "✓"; shade = Color::Green; }
        if (step.status == StepStatus::Failed) { marker = "✗"; shade = Color::Red; }
        if (step.status == StepStatus::Skipped) { marker = "−"; shade = Color::GrayDark; }
        auto row = hbox({text(" " + marker + " ") | color(shade), text(entry.label) | flex});
        if (entry.focused) { row |= inverted; row |= focus; }
        return row;
    };
    auto progress_menu = Menu(&batch_titles, &progress_selected, progress_option);
    auto stop_button = Button("Остановить после текущего шага", [&] { stop_batch = true; }, action_button_style);
    auto progress_details = Button("Подробности шага", [&] {
        if (!batch_steps.empty()) display(batch_steps.at(static_cast<std::size_t>(progress_selected)).detail);
    }, action_button_style);
    auto done_button = Button("Готово", [&] { progress_shown = false; action_menu->TakeFocus(); }, action_button_style);
    auto progress_buttons = Container::Horizontal({
        Maybe(stop_button, [&] { return batch_running; }),
        Maybe(progress_details, [&] { return !batch_running; }),
        Maybe(done_button, [&] { return !batch_running; })
    });
    progress_menu |= CatchEvent([&](Event event) {
        if (event == Event::Tab) { progress_buttons->TakeFocus(); return true; }
        return false;
    });
    auto progress_content = Container::Vertical({progress_menu, progress_buttons});
    auto progress_view = Renderer(progress_content, [&] {
        std::size_t complete = 0, failed = 0, skipped = 0;
        for (const auto& step : batch_steps) {
            if (step.status == StepStatus::Done) ++complete;
            if (step.status == StepStatus::Failed) ++failed;
            if (step.status == StepStatus::Skipped) ++skipped;
        }
        const auto finished = complete + failed + skipped;
        const float fraction = batch_steps.empty() ? 0.0F : static_cast<float>(finished) / static_cast<float>(batch_steps.size());
        std::string detail;
        if (!batch_steps.empty()) {
            detail = batch_steps.at(static_cast<std::size_t>(progress_selected)).detail;
            if (detail.size() > 280) detail = detail.substr(0, 280) + "…";
        }
        const bool has_current = batch_running && !batch_titles.empty();
        return vbox({
            text(batch_running ? "Применение выбранных настроек" : failed ? "Выполнение завершено с ошибками" : "Выполнение завершено") | bold,
            has_current ? hbox({spinner(3, progress_clock->frame()) | color(Color::Cyan) | bold,
                text(" Текущий шаг: " + batch_titles.at(static_cast<std::size_t>(progress_selected)))}) : text(""),
            hbox({gauge(fraction) | flex | color(failed ? Color::Red : Color::Cyan),
                text("  " + std::to_string(finished) + " / " + std::to_string(batch_steps.size()))}),
            text("Готово: " + std::to_string(complete) + "   Ошибки: " + std::to_string(failed) + "   Пропущено: " + std::to_string(skipped)),
            separator(), progress_menu->Render() | vscroll_indicator | frame | flex,
            separator(), paragraph(detail) | size(HEIGHT, LESS_THAN, 4),
            text(batch_running ? (stop_batch ? "Остановка запрошена; текущий шаг будет завершён." : "Настройки применяются последовательно, интерфейс продолжает работать.") :
                "Завершённые изменения сохранены. Переключатель ВЫКЛ выполняет откат.") | dim,
            separator(), progress_buttons->Render()
        }) | size(WIDTH, LESS_THAN, 105) | size(HEIGHT, LESS_THAN, 28) | border;
    });
    root_view |= Modal(progress_view, &progress_shown);
    root_view |= Modal(dialog_view, &modal_shown);
    auto category_confirm = Button("Выбрать", choose_category, action_button_style);
    auto category_cancel = Button("Отмена", [&] {
        category_open = false; action_menu->TakeFocus();
    }, action_button_style);
    auto category_controls = Container::Horizontal({category_confirm, category_cancel});
    category_choices |= CatchEvent([&](Event event) {
        if (event == Event::Tab) { category_controls->TakeFocus(); return true; }
        return false;
    });
    auto category_content = Container::Vertical({category_choices, category_controls});
    auto category_dialog = Renderer(category_content, [&] {
        return vbox({
            text("Категории оптимизаций") | bold,
            separator(), category_choices->Render() | vscroll_indicator | frame | flex,
            separator(), category_controls->Render()
        }) | size(WIDTH, LESS_THAN, 46) | size(HEIGHT, LESS_THAN, 21) | border;
    });
    root_view |= Modal(category_dialog, &category_open);
    auto editor_scope = Checkbox("Постоянно: повторять при загрузке", &editor_persistent);
    auto editor_save = Button("Сохранить выбор", [&] {
        try {
            auto action = options.at(editor_index);
            std::map<std::string, std::string> values;
            for (std::size_t i = 0; i < editor_specs.size(); ++i) values[editor_specs[i].name] = editor_values[i];
            action.persistent = editor_persistent;
            options[editor_index] = configure_action(action, values);
            switches[editor_index].unavailable_reason = tweak_unavailable(options[editor_index], engine_for(action));
            if (options[editor_index].kind == Kind::Sysctl || options[editor_index].kind == Kind::Sysfs)
                switches[editor_index].available = switches[editor_index].unavailable_reason.empty();
            update_count();
            editor_open = false;
            status = "Параметры выбраны. Переключите тумблер и нажмите «Применить».";
            action_menu->TakeFocus();
        } catch (const std::exception& error) { editor_error = error.what(); }
    }, action_button_style);
    auto editor_defaults = Button("По умолчанию", [&] {
        for (std::size_t i = 0; i < editor_specs.size(); ++i) editor_values[i] = editor_specs[i].default_value;
        editor_persistent = false; editor_error.clear();
    }, action_button_style);
    auto editor_cancel = Button("Отмена", [&] { editor_open = false; action_menu->TakeFocus(); }, action_button_style);
    auto editor_buttons = Container::Horizontal({editor_save, editor_defaults, editor_cancel});
    auto editor_content = Container::Vertical({editor_fields,
        Maybe(editor_scope, [&] { return options[editor_index].kind == Kind::Sysfs; }), editor_buttons});
    auto editor_view = Renderer(editor_content, [&] {
        Elements fields{text("Настройка параметров") | bold, paragraph(options[editor_index].title), separator(),
            paragraph(editor_current) | dim | size(HEIGHT, LESS_THAN, 4)};
        for (std::size_t i = 0; i < editor_specs.size(); ++i) {
            const auto& spec = editor_specs[i];
            fields.push_back(hbox({text(spec.label + ": "), editor_inputs[i]->Render() | size(WIDTH, EQUAL, 14),
                text(" " + spec.unit + " [" + std::to_string(spec.minimum) + ".." + std::to_string(spec.maximum) + "]")}));
            fields.push_back(paragraph(spec.explanation) | dim);
        }
        if (options[editor_index].kind == Kind::Sysfs) fields.push_back(editor_scope->Render());
        if (!editor_error.empty()) fields.push_back(paragraph(editor_error) | color(Color::Red));
        fields.push_back(separator()); fields.push_back(editor_buttons->Render());
        return vbox(std::move(fields)) | size(WIDTH, LESS_THAN, 100) | size(HEIGHT, LESS_THAN, 30) | border;
    });
    open_editor = [&] {
        if (visible.empty()) return;
        editor_index = index_of_selection();
        if (switches[editor_index].applied) { status = "Сначала выключите и примените откат, затем изменяйте параметры."; return; }
        editor_specs = action_parameters(options[editor_index]);
        if (editor_specs.empty() && options[editor_index].kind != Kind::Sysfs) {
            status = "У этой опции нет редактируемых параметров."; return;
        }
        editor_values.clear(); editor_values.reserve(editor_specs.size());
        for (const auto& spec : editor_specs) {
            const auto found = options[editor_index].parameters.find(spec.name);
            editor_values.push_back(found == options[editor_index].parameters.end() ? spec.default_value : found->second);
        }
        editor_fields->DetachAllChildren(); editor_inputs.clear();
        for (auto& value : editor_values) {
            auto input = Input(&value, "значение");
            editor_inputs.push_back(input); editor_fields->Add(input);
        }
        editor_error.clear(); editor_persistent = options[editor_index].persistent;
        try { editor_current = availability(options[editor_index], run_command); }
        catch (const std::exception& error) { editor_current = error.what(); }
        editor_open = true; editor_content->TakeFocus();
    };
    root_view |= Modal(editor_view, &editor_open);
    std::vector<std::string> profile_labels;
    for (const auto& profile : profiles()) profile_labels.push_back(profile.title);
    int profile_selected = 0;
    auto profile_menu = Menu(&profile_labels, &profile_selected);
    auto stage_profile = [&] {
        const auto& profile = profiles().at(static_cast<std::size_t>(profile_selected));
        std::string report = profile.title + '\n' + profile.description + "\n\n";
        for (const auto& id : profile.actions) {
            const auto found = std::find_if(options.begin(), options.end(), [&](const Action& action) { return action.id == id; });
            const auto index = static_cast<std::size_t>(found - options.begin());
            if (found == options.end()) continue;
            if (!switches[index].available) report += "Пропущено: " + found->title + " — " + switches[index].unavailable_reason + '\n';
            else if (switches[index].chosen) report += "Уже выбрано: " + found->title + '\n';
            else { toggle(index); report += "Выбрано: " + found->title + '\n'; }
        }
        update_count(); profile_open = false;
        display(report + "\nПроверьте тумблеры, исключите ненужные пункты и нажмите «Применить».");
    };
    auto profile_choose = Button("Выбрать пункты", stage_profile, action_button_style);
    auto profile_cancel = Button("Отмена", [&] { profile_open = false; action_menu->TakeFocus(); }, action_button_style);
    auto profile_controls = Container::Horizontal({profile_choose, profile_cancel});
    profile_menu |= CatchEvent([&](Event event) {
        if (event == Event::Return) { stage_profile(); return true; }
        if (event == Event::Tab) { profile_controls->TakeFocus(); return true; }
        return false;
    });
    auto profile_content = Container::Vertical({profile_menu, profile_controls});
    auto profile_view = Renderer(profile_content, [&] {
        return vbox({text("Профили задач") | bold, separator(), profile_menu->Render(),
            separator(), paragraph(profiles()[static_cast<std::size_t>(profile_selected)].description),
            paragraph("Подборка заполнит тумблеры. Применение — отдельной кнопкой.") | dim,
            separator(), profile_controls->Render()}) | size(WIDTH, LESS_THAN, 90) | border;
    });
    open_profiles = [&] { profile_open = true; profile_menu->TakeFocus(); };
    root_view |= Modal(profile_view, &profile_open);
    begin_batch = [&](const std::vector<std::size_t>& indices) {
        if (batch_worker.joinable()) batch_worker.join();
        batch_steps.clear(); batch_titles.clear(); progress_selected = 0;
        // Undo conflicting profiles first, then apply newly selected profiles.
        auto ordered = indices;
        std::stable_sort(ordered.begin(), ordered.end(), [&](auto left, auto right) {
            return switches[left].chosen < switches[right].chosen;
        });
        for (const auto index : ordered) {
            batch_steps.push_back({options[index].id, switches[index].chosen, StepStatus::Waiting, "Ожидает выполнения."});
            batch_titles.push_back(std::string(switches[index].chosen ? "ВКЛ  " : "ОТКАТ  ") + options[index].title);
        }
        stop_batch = false; batch_running = true; progress_shown = true;
        animation::RequestAnimationFrame();
        progress_menu->TakeFocus();
        const auto queue = batch_steps;
        const auto selected_options = options;
        batch_worker = std::jthread([&, queue, selected_options] {
            BatchExecutor execute = executor ? executor : BatchExecutor{[selected_options](const std::string& id, bool enable) {
                const auto& action = *std::find_if(selected_options.begin(), selected_options.end(), [&](const Action& option) { return option.id == id; });
                auto engine = engine_for(action);
                return enable ? engine.apply(action) : engine.undo(action);
            }};
            execute_batch(queue, execute, [&](std::size_t index, const BatchStep& step) {
                app.Post([&, index, step] {
                    batch_steps[index] = step;
                    if (step.status == StepStatus::Running) progress_selected = static_cast<int>(index);
                });
            }, [&] { return stop_batch.load(); });
            app.Post([&] { batch_running = false; refresh(); filter(); done_button->TakeFocus(); });
        });
    };
    root_view |= CatchEvent([&](Event event) {
        if (editor_open || profile_open) {
            if (event == Event::Escape) { editor_open = false; profile_open = false; action_menu->TakeFocus(); return true; }
            return false;
        }
        if (event == Event::CtrlC) {
            if (batch_running) { stop_batch = true; return true; }
            app.Exit(); return true;
        }
        if (progress_shown && !modal_shown) {
            if (event == Event::Escape) {
                if (!batch_running) { progress_shown = false; action_menu->TakeFocus(); }
                return true;
            }
            if (event == Event::Character('q')) return true;
        }
        if (event == Event::Escape && modal_shown) { modal_shown = false; pending = {}; return true; }
        if (event == Event::Escape && category_open) {
            category_open = false; filter(); action_menu->TakeFocus(); return true;
        }
        if (event == Event::Escape) { tabs_menu->TakeFocus(); return true; }
        if (event == Event::Character('q') && !modal_shown && tab != 2 && !search->Focused()) { app.Exit(); return true; }
        return false;
    });
    app.Loop(root_view);
    stop_batch = true;
    if (batch_worker.joinable()) batch_worker.join();
    return 0;
}
} // namespace hnight
