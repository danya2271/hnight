#include "hnight/core.hpp"

#include <ftxui/component/app.hpp>
#include <ftxui/component/component.hpp>
#include <ftxui/component/component_options.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>
#include <functional>
#include <sstream>
#include <unistd.h>

namespace hnight {
namespace {
ftxui::Element impact(const std::string& label, const Impact& value) {
    using namespace ftxui;
    const auto shade = value.level == "high" ? Color::Red : value.level == "medium" ? Color::Yellow : Color::Green;
    return vbox({hbox({text(label + ": ") | bold, text(value.level) | color(shade)}),
                 paragraph(value.description)});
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
    std::string status = "Просмотр доступен без root. Изменения — после подтверждения.";
    std::string age = std::to_string(config.days), keep = std::to_string(config.keep_versions);
    bool system_scope = geteuid() == 0;
    bool modal_shown = false;
    std::vector<std::string> log_lines;
    std::function<void()> pending;
    std::map<std::string, Unit> units;

    auto refresh = [&] {
        std::vector<std::string> names;
        for (const auto& action : catalog()) names.insert(names.end(), action.units.begin(), action.units.end());
        try { units = inspect_units(names, run_command); status = "Состояния служб обновлены."; }
        catch (const std::exception& error) { status = error.what(); }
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
    auto action_menu = Menu(&entries, &selected);
    auto preview = Button("План", [&] { guarded([&] { display(plan_action(catalog().at(static_cast<std::size_t>(selected)), run_command)); }); });
    auto apply = Button("Применить", [&] { guarded([&] {
        const auto& action = catalog().at(static_cast<std::size_t>(selected));
        if (action.kind == Kind::Manual) { display(describe(action)); return; }
        const auto id = action.id;
        display(plan_action(action, run_command) + "\nПодтверждение изменит систему. Прочитайте последствия UX.",
            [&, id] { guarded([&] { display(Engine{}.apply(find_action(id))); refresh(); }); });
    }); });
    auto undo = Button("Откатить", [&] {
        const auto id = catalog().at(static_cast<std::size_t>(selected)).id;
        display("Восстановить исходные настройки/состояния служб из /var/lib/hnight/" + id +
            ".state?\nЗавершённые сеансы, задачи и удалённые кеши не восстанавливаются.",
            [&, id] { guarded([&] { display(Engine{}.undo(find_action(id))); refresh(); }); });
    });
    auto reload = Button("Обновить", refresh);
    auto action_buttons = Container::Horizontal({preview, apply, undo, reload});
    action_menu |= CatchEvent([&](Event event) {
        if (event == Event::Tab) { action_buttons->TakeFocus(); return true; }
        if (event == Event::Return) {
            guarded([&] { display(plan_action(catalog().at(static_cast<std::size_t>(selected)), run_command)); });
            return true;
        }
        return false;
    });
    auto actions = Container::Vertical({action_menu, action_buttons});
    auto actions_page = Renderer(actions, [&] {
        const auto& action = catalog().at(static_cast<std::size_t>(selected));
        Elements state;
        for (const auto& name : action.units) {
            const auto found = units.find(name);
            if (found == units.end() || found->second.load == "not-found") continue;
            const auto& unit = found->second;
            state.push_back(text(unit.id + ": " + unit.active + " / " + unit.enabled +
                (unit.memory ? " / " + format_bytes(unit.memory) : "")));
        }
        if (state.empty()) state.push_back(text(action.units.empty() ? "Настройки: откройте «План»" : "Units не найдены"));
        auto details = vbox({
            text(action.id) | bold | color(Color::Cyan),
            paragraph(action.description), separator(),
            impact("Производительность", action.performance), impact("ОЗУ", action.ram),
            impact("Диск", action.disk), impact("UX", action.ux),
            paragraph(action.warning) | color(Color::Yellow),
            paragraph("Источник: " + action.source) | dim, separator(), vbox(std::move(state))
        });
        return vbox({
            hbox({action_menu->Render() | vscroll_indicator | frame | size(WIDTH, EQUAL, 37),
                  separator(), details | flex | yframe}) | flex,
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
            tabs_menu->Render(), separator(), pages->Render() | flex,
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
