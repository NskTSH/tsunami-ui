// Included in DataSourceInspector.cpp after its private Request/Outcome types.
#include <utility>
// No duplicate terrain decoder: the existing inspect transform is unchanged.
class DataSourceInspector::InspectionTask final : public QThread
{
public:
    InspectionTask(std::shared_ptr<Request> request, std::shared_ptr<std::atomic_bool> cancellation)
        : request_(std::move(request)), cancellation_(std::move(cancellation)) {}
    ~InspectionTask() override
    {
        cancel();
        // Standalone/miswired safety fallback stays. The registered normal
        // path posts deletion only after native exit, so this returns at once.
        wait();
    }
    void cancel() { cancellation_->store(true); requestInterruption(); }
    Outcome takeOutcome() { return std::move(outcome_); } // owner, after native exit
protected:
    void run() override
    {
        auto request = std::move(request_);
        outcome_ = DataSourceInspector::inspect(*request, cancellation_);
        request.reset(); // dispose worker capture before QThread finishes
    }
private:
    std::shared_ptr<Request> request_;
    std::shared_ptr<std::atomic_bool> cancellation_;
    Outcome outcome_;
};
