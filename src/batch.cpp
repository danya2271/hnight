#include "hnight/core.hpp"

#include <exception>

namespace hnight {
void execute_batch(std::vector<BatchStep> steps, const BatchExecutor& execute,
                   const std::function<void(std::size_t, const BatchStep&)>& notify,
                   const std::function<bool()>& stop) {
    bool failed = false;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        auto& step = steps[i];
        if (failed || stop()) {
            step.status = StepStatus::Skipped;
            step.detail = failed ? "Пропущено после ошибки предыдущего действия." : "Остановлено пользователем до начала действия.";
            notify(i, step);
            continue;
        }
        step.status = StepStatus::Running;
        step.detail = "Сохранение исходного состояния и применение настройки…";
        notify(i, step);
        try {
            step.detail = execute(step.id, step.enable);
            step.status = StepStatus::Done;
        } catch (const std::exception& error) {
            step.detail = error.what();
            step.status = StepStatus::Failed;
            failed = true;
        } catch (...) {
            step.detail = "Неизвестная ошибка. Проверьте сохранённое состояние перед повтором.";
            step.status = StepStatus::Failed;
            failed = true;
        }
        notify(i, step);
    }
}
} // namespace hnight
