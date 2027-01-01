#pragma once
#include <Process/GenericProcessFactory.hpp>
#include <Process/Script/ScriptEditor.hpp>

#include <Gfx/TexturePort.hpp>

#include <Control/DefaultEffectItem.hpp>
#include <Effect/EffectFactory.hpp>

#include <score/tools/ThreadPool.hpp>

#include <QCoreApplication>
#include <QPointer>

#include <Threedim/RaytracePipeline/Process.hpp>

#include <atomic>
#include <memory>

namespace Gfx::RaytracePipeline
{
struct LanguageSpec
{
  static constexpr const char* language = "GLSL";
};

// One source, one editor: the shader has no vertex stage to show a tab for.
//
// "Compile" runs the compiler of the stages, which takes seconds for a large
// shader: on a worker thread. The source is replaced once it has said yes.
// Closing the editor does not take the edit back; compiling again, another
// source in the meantime (a preset, an undo), or removing the process, does.
class ScriptEditDialog final
    : public Process::ProcessScriptEditDialog<Model, Model::p_source, LanguageSpec>
{
public:
  ScriptEditDialog(
      const Model& process, const score::DocumentContext& ctx, QWidget* parent)
      : ProcessScriptEditDialog{process, ctx, parent}
  {
    // Opened while the process runs, and renders nothing
    for(auto* outlet : process.outlets())
      if(auto* out = qobject_cast<TextureOutlet*>(outlet); out && !out->nodeError.isEmpty())
      {
        setError(0, out->nodeError);
        break;
      }
  }

  void on_accepted() override
  {
    if(m_cancel)
      *m_cancel = true;
    m_cancel.reset();
    if(m_processGone)
      return;

    setError(0, QString{});
    const QString source = text();
    if(source == m_process.source())
      return;
    auto program = m_process.parseSource(source);
    if(!program)
      return;
    setError(0, QCoreApplication::translate("Gfx::RaytracePipeline", "Compiling..."));

    m_cancel = std::make_shared<std::atomic_bool>(false);
    connect(&m_process, &QObject::destroyed, qApp, [cancel = m_cancel] {
      *cancel = true;
    });

    auto job = std::make_shared<Compilation>(
        this, &m_process, m_context, m_process.source(), source, *std::move(program),
        m_cancel);
    score::TaskPool::instance().post([job = std::move(job)]() mutable {
      job->report = compileRaytraceStages(job->program, {}, job->cancel.get());
      auto* app = QCoreApplication::instance();
      if(app && !*job->cancel)
        QMetaObject::invokeMethod(
            app, [job = std::move(job)] { finish(*job); }, Qt::QueuedConnection);
    });
  }

  void setText(const QString& str) override
  {
    // What was compiled is the source now; the editor may be ahead of it.
    if(!m_applying)
      ProcessScriptEditDialog::setText(str);
  }

private:
  struct Compilation
  {
    QPointer<ScriptEditDialog> dialog;
    QPointer<const Model> process;
    //! Lives as long as the process.
    const score::DocumentContext& context;
    //! What the process had when the compilation started.
    QString replaced;
    QString source;
    ProcessedProgram program;
    std::shared_ptr<std::atomic_bool> cancel;
    RaytraceCompileReport report{};
  };

  static void finish(const Compilation& job)
  {
    if(*job.cancel || !job.process)
      return;
    const Model& process = *job.process;
    if(job.dialog)
    {
      job.dialog->m_cancel.reset();
      job.dialog->setError(0, QString{});
    }
    // The edit was of a source the process does not have any more.
    if(process.source() != job.replaced)
      return;
    if(!process.reportCompilation(job.program, job.report)
       || job.source == process.source())
      return;

    if(job.dialog)
      job.dialog->m_applying = true;
    CommandDispatcher<>{job.context.commandStack}.submit(
        new score::StaticPropertyCommand<Model::p_source>{
            process, job.source, job.context});
    if(job.dialog)
      job.dialog->m_applying = false;
  }

  std::shared_ptr<std::atomic_bool> m_cancel;
  bool m_applying{};
};

using LayerFactory = Process::ScriptLayerFactory_T<
    Gfx::RaytracePipeline::Model, Gfx::RaytracePipeline::ScriptEditDialog>;
}
