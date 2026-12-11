// Included after DomainBuilderWidget.h. The original bounded inspection lambda
#include <utility>
// is supplied unchanged; no source decoder or physical method is duplicated.
class DomainBuilderWidget::InspectionTask final : public QThread
{
public:
    InspectionTask(std::function<InspectionOutcome()> operation,
        std::shared_ptr<std::atomic_bool> cancellation)
        : operation_(std::move(operation)), cancellation_(std::move(cancellation)) {}
    ~InspectionTask() override { cancel(); wait(); } // standalone safety fallback
    void cancel() { cancellation_->store(true); requestInterruption(); }
    InspectionOutcome takeOutcome() { return std::move(outcome_); }
protected:
    void run() override
    {
        auto operation = std::move(operation_);
        try { outcome_ = operation(); }
        catch (const std::exception& error) { outcome_.report.insert("error", QString::fromUtf8(error.what())); }
        catch (...) { outcome_.report.insert("error", DomainBuilderWidget::tr("Source inspection failed without publication.")); }
        operation = {}; // release worker-only capture before finished/native tail
    }
private:
    std::function<InspectionOutcome()> operation_;
    std::shared_ptr<std::atomic_bool> cancellation_;
    InspectionOutcome outcome_;
};
