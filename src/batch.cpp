#include "hnight/core.hpp"

#include <exception>

namespace hnight {
void execute_batch(std::vector<BatchStep> steps, const BatchExecutor& execute,
                   const std::function<void(std::size_t, const BatchStep&)>& notify,
                   const std::function<bool()>& stop) {
    for (std::size_t i = 0; i < steps.size(); ++i) {
        auto& step = steps[i];
        if (stop()) {
            step.status = StepStatus::Skipped;
            step.detail = "Остановлено пользователем до начала действия.";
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
        } catch (...) {
            step.detail = "Неизвестная ошибка. Проверьте сохранённое состояние перед повтором.";
            step.status = StepStatus::Failed;
        }
        notify(i, step);
    }
}
} // namespace hnight
