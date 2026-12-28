/* -*- c-basic-offset: 4 indent-tabs-mode: nil -*-  vi:set ts=8 sts=4 sw=4: */

/*
    Tony
    An intonation analysis and annotation tool
    Centre for Digital Music, Queen Mary, University of London.
    This file copyright 2006-2012 Chris Cannam and QMUL.
    
    This program is free software; you can redistribute it and/or
    modify it under the terms of the GNU General Public License as
    published by the Free Software Foundation; either version 2 of the
    License, or (at your option) any later version.  See the file
    COPYING included with this distribution for more information.
*/

#include "Analyser.h"
#include "PitchCandidates.h"
#include "PlaybackSettings.h"

#include "transform/TransformFactory.h"
#include "transform/ModelTransformer.h"
#include "transform/ModelTransformerFactory.h"
#include "transform/FeatureExtractionModelTransformer.h"
#include "framework/Document.h"
#include "data/model/WaveFileModel.h"
#include "view/Pane.h"
#include "view/PaneStack.h"
#include "layer/Layer.h"
#include "layer/TimeValueLayer.h"
#include "layer/NoteLayer.h"
#include "layer/FlexiNoteLayer.h"
#include "layer/WaveformLayer.h"
#include "layer/ColourDatabase.h"
#include "layer/ColourMapper.h"
#include "layer/LayerFactory.h"
#include "layer/SpectrogramLayer.h"
#include "layer/Colour3DPlotLayer.h"
#include "data/model/SparseTimeValueModel.h"
#include "data/model/NoteModel.h"
#include "data/fileio/AudioFileReader.h"
#include "data/fileio/AudioFileReaderFactory.h"
#include "data/fileio/FileSource.h"
#include "data/fileio/WavFileReader.h"

#include <QSettings>
#include <QMutexLocker>
#include <QElapsedTimer>

#include <algorithm>
#include <memory>

using std::vector;
using std::cerr;
using std::endl;

using namespace sv;

// The two pYIN outputs of a full analysis, and the step size they are
// run at: the grid every result of ours sits on
static const QString pyinPlugin = "pYIN";
static const QString pyinBase = "vamp:pyin:pyin:";
static const QString pyinPitchOutput = "smoothedpitchtrack";
static const QString pyinNotesOutput = "notes";
static const int analysisStepSize = 256;

// The pyin fork's voice track outputs (voicetracks), by VoiceTracks::Voice
static const QString pyinVoiceOutputs[VoiceTracks::voiceCount] = {
    "strongestvoice", "lowervoice", "highervoice"
};

namespace {

// A layer's voiced pitches within the selection
PitchCandidates::Track
trackWithin(const Layer *layer, Selection sel)
{
    PitchCandidates::Track track;
    if (!layer) return track;
    auto model = ModelById::getAs<SparseTimeValueModel>(layer->getModel());
    if (!model) return track;
    for (const Event &e : model->getEventsStartingWithin
             (sel.getStartFrame(), sel.getEndFrame() - sel.getStartFrame())) {
        if (e.getValue() > 0) {
            track.push_back({ e.getFrame(), e.getValue() });
        }
    }
    return track;
}

}

Analyser::Analyser(ColorScheme colorScheme) :
    m_colorScheme(colorScheme),
    m_document(0),
    m_paneStack(0),
    m_pane(0),
    m_currentCandidate(-1),
    m_displayRatio(1.0),
    m_reAnalysisDone(false),
    m_candidatesVisible(false),
    m_currentAsyncHandle(0),
    m_rangedStart(0),
    m_rangedEnd(0),
    m_rangedMergeStart(0),
    m_rangedMergeEnd(0),
    m_rangedClippedEnd(false),
    m_rangedGate(VoiceThreshold::kOff, VoiceGate::windowOffset()),
    m_rangedMergeHeld(false),
    m_plainAnalysis(false),
    m_analysisOptions(nullptr),
    m_waveformFaded(false)
{
    QSettings settings;
    settings.beginGroup("LayerDefaults");
    settings.setValue
        ("timevalues",
         QString("<layer verticalScale=\"%1\" plotStyle=\"%2\" "
                 "scaleMinimum=\"%3\" scaleMaximum=\"%4\"/>")
         .arg(int(TimeValueLayer::AutoAlignScale))
         .arg(int(TimeValueLayer::PlotPoints))
         .arg(27.5f).arg(880.f)); // temporary values: better get the real extents of the data from the model
    settings.setValue
        ("flexinotes",
         QString("<layer verticalScale=\"%1\"/>")
         .arg(int(FlexiNoteLayer::AutoAlignScale)));
    settings.endGroup();
}

Analyser::~Analyser()
{
    // A ranged analysis still running would go on writing into models
    // the document is about to release, and its temporary layers would
    // be left in the document with nobody left who knows what they are
    discardRangedAnalysis();
}

std::map<QString, QVariant>
Analyser::getAnalysisSettings()
{
    return { { "precision-analysis", false },
             { "lowamp-analysis", true },
             { "onset-analysis", true },
             { "prune-analysis", true },
             { "voice-to-follow", int(FollowStrongest) }
    };
}

AnalysisSettings::Values
Analyser::getUserAnalysisSettings()
{
    QSettings settings;
    return AnalysisSettings::fromSettings(settings, getAnalysisSettings());
}

int
Analyser::voiceToFollow(const AnalysisSettings::Values &options)
{
    auto it = options.find("voice-to-follow");
    int follow = (it == options.end() ? int(FollowStrongest)
                  : it->second.toInt());
    // Only what Analysis > Voice to Follow offers, so that the menu
    // shows what the analysis does
    return follow == FollowLower ? FollowLower : FollowStrongest;
}

AnalysisSettings::Values
Analyser::getAnalysisOptions() const
{
    if (m_analysisOptions) return *m_analysisOptions;
    return getUserAnalysisSettings();
}

QString
Analyser::newFileLoaded(Document *doc, ModelId model,
			PaneStack *paneStack, Pane *pane,
			bool deferAnalysis)
{
    m_document = doc;
    m_fileModel = model;
    m_paneStack = paneStack;
    m_pane = pane;

    if (!ModelById::isa<WaveFileModel>(m_fileModel)) {
        return "Internal error: Analyser::newFileLoaded() called with no model, or a non-WaveFileModel";
    }
    
    // By member pointer: this class is outside namespace sv, so moc
    // records the slot as taking sv::Layer *, which a SLOT() string
    // saying Layer * never matches.  Unique, because this is called
    // again with the same document for every take
    connect(doc, &Document::layerAboutToBeDeleted,
            this, &Analyser::layerAboutToBeDeleted,
            Qt::UniqueConnection);

    QSettings settings;
    settings.beginGroup("Analyser");
    bool autoAnalyse = settings.value("auto-analysis", true).toBool();
    settings.endGroup();

    return doAllAnalyses(autoAnalyse && !deferAnalysis);
}

QString
Analyser::analyseExistingFile()
{
    if (!m_document) return "Internal error: Analyser::analyseExistingFile() called with no document present";

    if (!m_pane) return "Internal error: Analyser::analyseExistingFile() called with no pane present";

    if (m_fileModel.isNone()) return "Internal error: Analyser::analyseExistingFile() called with no model present";

    // The layers removed below are kept alive by the undo history, so
    // an analysis still running on them would carry on unseen
    cancelAnalyses();

    if (m_layers[PitchTrack]) {
        m_document->removeLayerFromView(m_pane, m_layers[PitchTrack]);
        m_layers[PitchTrack] = 0;
    }
    if (m_layers[Notes]) {
        m_document->removeLayerFromView(m_pane, m_layers[Notes]);
        m_layers[Notes] = 0;
    }

    // Until the analysis below has made the track again, should it
    // fail; and the voice tracks are those of the analysis it replaces
    m_analysedWith.reset();
    clearVoiceTracks();

    return doAllAnalyses(true);
}

QString
Analyser::doAllAnalyses(bool withPitchTrack)
{
    // Candidates of the analysis being replaced. Only forgotten, they
    // would stay in the pane: nothing takes a layer of ours out but us
    discardPitchCandidates();

    // Note that we need at least one main-model layer (time ruler,
    // waveform or what have you). It could be hidden if we don't want
    // to see it but it must exist.

    QString warning, error;

    cerr << "Analyser::newFileLoaded: about to check visualisations etc" << endl;

    // This isn't fatal -- we can proceed without
    // visualisations. Other failures are fatal though.
    warning = addVisualisations();

    error = addWaveform();
    if (error != "") return error;

    if (withPitchTrack) {
        error = addAnalyses();
        if (error != "") return error;
    } else {
        // No analysis to run, but pitch and notes layers may be there for
        // us all the same: a session restore with auto-analysis switched
        // off, or another audio file swapped under the layers of a take
        (void)claimExistingAnalyses(false);
    }

    loadState(Audio);
    loadState(PitchTrack);
    loadState(Notes);
    loadState(Spectrogram);

    silenceSecondaryAnalysisLayers();

    stackLayers();

    applyDisplayRatio();
    emit layersChanged();

    return warning;
}

void
Analyser::cancelAnalyses()
{
    std::vector<Layer *> derived(m_reAnalysisCandidates.begin(),
                                 m_reAnalysisCandidates.end());
    for (Component c : { PitchTrack, Notes }) {
        auto it = m_layers.find(c);
        if (it != m_layers.end() && it->second) derived.push_back(it->second);
    }

    auto mtf = ModelTransformerFactory::getInstance();
    for (Layer *layer : derived) {
        ModelId modelId = layer->getModel();
        // cancel() returns once the transform thread has exited; it
        // does nothing if the transform has already finished
        if (!modelId.isNone()) mtf->cancel(modelId);
    }

    // A ranged analysis is cancelled the same way, and there is then
    // nothing worth merging from it, so its temporary layers go too; and
    // so does a run making the voice tracks, which is either of the
    // analysis cancelled above or a run of its own
    discardRangedAnalysis();
    discardVoiceRun();
}

void
Analyser::fileClosed()
{
    cerr << "Analyser::fileClosed" << endl;
    cancelAnalyses();
    {
        // A re-analysis of a frequency range still on its way: cancelled
        // while the document is still here, and forgotten. When the
        // document is deleted it tells the creation so, and the creation
        // reports to nobody (Document::createDerivedLayersAsync()): kept,
        // the handle would be left to a creation that has deleted itself
        QMutexLocker locker(&m_asyncMutex);
        if (m_currentAsyncHandle && m_document) {
            m_document->cancelAsyncLayerCreation(m_currentAsyncHandle);
        }
        m_currentAsyncHandle = 0;
    }
    clearVoiceTracks();
    m_layers.clear();
    m_analysedWith.reset();
    m_reAnalysisCandidates.clear();
    m_currentCandidate = -1;
    m_reAnalysingSelection = Selection();
}

void
Analyser::removeAllLayers()
{
    cerr << "Analyser::removeAllLayers" << endl;

    // Before any model is released: see cancelAnalyses()
    cancelAnalyses();

    // First discard any re-analysis candidate layers (these are not in
    // m_layers, but they are registered with the document).
    discardPitchCandidates();

    // Remove and delete each layer this analyser owns, in reverse stacking
    // order (Notes on top, then PitchTrack, Spectrogram, Audio at bottom).
    // We iterate over a fixed order rather than the map itself because
    // deleteLayer() can trigger layerAboutToBeDeleted() which modifies m_layers.
    static const Component order[] = { Notes, Spectrogram, PitchTrack, Audio };

    for (Component c : order) {
        auto it = m_layers.find(c);
        if (it == m_layers.end() || !it->second) continue;

        Layer *layer = it->second;
        it->second = nullptr; // clear before deleteLayer fires the slot

        if (m_document) {
            // Use deleteLayer(force=true) directly — do NOT call
            // removeLayerFromView first.
            //
            // removeLayerFromView creates a RemoveLayerCommand in the undo
            // history with m_added=false.  If deleteLayer then destroys the
            // layer object, that command holds a dangling pointer.  When
            // CommandHistory is later cleared (e.g. on closeSession) the
            // RemoveLayerCommand destructor checks !m_added and calls
            // m_d->deleteLayer(m_layer) on the already-deleted layer —
            // use-after-free / crash, and the old model stays alive in the
            // undo entry, causing its orange dots to reappear.
            //
            // deleteLayer(force=true) removes the layer from all views
            // internally (without generating any undo command), then
            // releases the model if unreferenced and deletes the layer.
            // This is the correct path for a silent, non-undoable replace.
            m_document->deleteLayer(layer, true);
        }
    }

    // fileClosed() clears the rest of the state (candidates, selection, etc.)
    fileClosed();
}

void
Analyser::releaseLayers()
{
    cerr << "Analyser::releaseLayers" << endl;

    // Before any model is released: see cancelAnalyses().  This also has
    // to happen before the pitch and notes models are given another
    // source model, which is what the caller does next
    cancelAnalyses();

    // The candidates are of the audio that is going
    discardPitchCandidates();

    // Only the waveform goes.  Deleting it releases the audio model
    // behind it, as nothing else holds a layer on it; the file stays on
    // disk.  deleteLayer(force=true) and not removeLayerFromView, for the
    // reasons set out in removeAllLayers()
    if (Layer *audio = m_layers[Audio]) {
        m_layers[Audio] = nullptr; // before deleteLayer fires the slot
        if (m_document) m_document->deleteLayer(audio, true);
    }

    // The pitch and notes layers are simply forgotten: they stay in the
    // pane with their events, and fileClosed() clears the rest of the
    // state.  From here this analyser owns nothing, so deleting it -- or
    // deleting a layer it used to own -- disturbs nobody
    fileClosed();
}

bool
Analyser::getDisplayFrequencyExtents(double &min, double &max)
{
    if (!m_layers[Spectrogram]) return false;
    return m_layers[Spectrogram]->getDisplayExtents(min, max);
}

bool
Analyser::setDisplayFrequencyExtents(double min, double max)
{
    if (!m_layers[Spectrogram]) return false;
    m_layers[Spectrogram]->setDisplayExtents(min, max);
    return true;
}

void
Analyser::setDisplayRatio(double ratio)
{
    m_displayRatio = ratio;
    applyDisplayRatio();
}

void
Analyser::applyDisplayRatio()
{
    for (Component c : { Spectrogram, PitchTrack, Notes }) {
        if (m_layers[c]) m_layers[c]->setDisplayRatio(m_displayRatio);
    }
    for (Layer *layer : m_reAnalysisCandidates) {
        layer->setDisplayRatio(m_displayRatio);
    }
}

void
Analyser::getPitchOnShow(sv_frame_t start, sv_frame_t end,
                         std::vector<double> &values) const
{
    if (end <= start) return;

    if (isVisible(PitchTrack)) {
        auto model = ModelById::getAs<SparseTimeValueModel>
            (m_layers[PitchTrack]->getModel());
        if (model) {
            for (const Event &e : model->getEventsSpanning(start, end - start)) {
                values.push_back(e.getValue() * m_displayRatio);
            }
        }
    }

    // A note that starts before the pane and ends in it is on show too:
    // spanning, not within
    if (isVisible(Notes)) {
        auto model = ModelById::getAs<NoteModel>
            (m_layers[Notes]->getModel());
        if (model) {
            for (const Event &e : model->getEventsSpanning(start, end - start)) {
                values.push_back(e.getValue() * m_displayRatio);
            }
        }
    }
}

int
Analyser::getInitialAnalysisCompletion()
{
    int completion = 0;

    if (m_layers[PitchTrack]) {
        completion = m_layers[PitchTrack]->getCompletion(m_pane);
    }

    if (m_layers[Notes]) {
        int c = m_layers[Notes]->getCompletion(m_pane);
        if (c < completion) completion = c;
    }
    
    return completion;
}

void
Analyser::layerCompletionChanged(ModelId)
{
    if (getInitialAnalysisCompletion() < 100) {
        return;
    }

    emit initialAnalysisCompleted();

    if (!m_layers[Audio]) {
        return;
    }

    // Extend pitch-track and note layers so as to nominally end at
    // the same time as the audio. This affects any time-filling done
    // on export etc.

    auto audioModel = ModelById::get(m_layers[Audio]->getModel());
    sv_frame_t endFrame = audioModel->getEndFrame();
        
    if (m_layers[PitchTrack]) {
        auto model = ModelById::getAs<SparseTimeValueModel>
            (m_layers[PitchTrack]->getModel());
        if (model) {
            model->extendEndFrame(endFrame);
        }
    }

    if (m_layers[Notes]) {
        auto model = ModelById::getAs<NoteModel>
            (m_layers[Notes]->getModel());
        if (model) {
            model->extendEndFrame(endFrame);
        }
    }
}

QString
Analyser::addVisualisations()
{
    if (m_fileModel.isNone()) return "Internal error: Analyser::addVisualisations() called with no model present";

    // The secondary (singing/recording) analyser shares the primary pane.
    // A spectrogram for the singing track would be visually confusing and
    // would incorrectly steal the primary analyser's spectrogram layer.
    // Simply skip the spectrogram for the secondary colour scheme.
    if (m_colorScheme == SecondaryColors) {
        m_layers[Spectrogram] = nullptr;
        return "";
    }

    // A spectrogram, off by default. Must go at the back because it's
    // opaque

/* This is roughly what we'd do for a constant-Q spectrogram, but it
   currently has issues with y-axis alignment
  
    TransformFactory *tf = TransformFactory::getInstance();

    QString name = "Constant-Q";
    QString base = "vamp:cqvamp:cqvamp:";
    QString out = "constantq";

    QString notFound = tr("Transform \"%1\" not found, spectrogram will not be enabled.<br><br>Is the %2 Vamp plugin correctly installed?");
    if (!tf->haveTransform(base + out)) {
	return notFound.arg(base + out).arg(name);
    }

    Transform transform = tf->getDefaultTransformFor
        (base + out, m_fileModel->getSampleRate());
    transform.setParameter("bpo", 36);

    Colour3DPlotLayer *spectrogram = qobject_cast<Colour3DPlotLayer *>
        (m_document->createDerivedLayer(transform, m_fileModel));

    if (!spectrogram) return tr("Transform \"%1\" did not run correctly (no layer or wrong layer type returned)").arg(base + out);
*/    

    // As with all the visualisation layers, if we already have one in
    // the pane we do not create another, just record its
    // existence. (We create a new one when loading a new audio file,
    // but just note the existing one when loading a complete session.)

    for (int i = 0; i < m_pane->getLayerCount(); ++i) {
        SpectrogramLayer *existing = qobject_cast<SpectrogramLayer *>
            (m_pane->getLayer(i));
        if (existing) {
            // Only claim this spectrogram if it belongs to the main model
            // (i.e. it is a main-model layer derived from our file model).
            // In dual-analyser mode the pane is shared, so we must not
            // steal a spectrogram that was created by the other analyser.
            ModelId existingModel = existing->getModel();
            if (existingModel == m_fileModel ||
                existingModel == m_document->getMainModel()) {
                cerr << "recording existing spectrogram layer (matching main model)" << endl;
                m_layers[Spectrogram] = existing;
                return "";
            }
        }
    }

    SpectrogramLayer *spectrogram = qobject_cast<SpectrogramLayer *>
        (m_document->createMainModelLayer(LayerFactory::MelodicRangeSpectrogram));

    spectrogram->setColourMap((int)ColourMapper::BlackOnWhite);
    spectrogram->setNormalization(ColumnNormalization::Hybrid);
    // This magical scale factor happens to get us a similar display
    // to Tony v1.0
    spectrogram->setGain(0.25f);
    // attachLayerToView() and not addLayerToView() throughout this class:
    // an analyser's layers are Tony's own furniture, made and taken away
    // by the analyser itself (removeAllLayers() and releaseLayers() use
    // deleteLayer(force), which leaves an AddLayerCommand holding a
    // deleted layer).  The undo history is for what the user did -- and
    // after a take its top entry must be the take
    m_document->attachLayerToView(m_pane, spectrogram);
    spectrogram->setLayerDormant(m_pane, true);

    m_layers[Spectrogram] = spectrogram;

    return "";
}

QString
Analyser::addWaveform()
{
    // Our waveform layer is just a shadow, light grey and taking up
    // little space at the bottom.

    // As with the spectrogram above, if one exists already we just
    // use it -- but only if it's associated with our file model.
    // In dual-track mode, the pane may already have a waveform layer
    // belonging to the primary analyser; we must not steal it.
    for (int i = 0; i < m_pane->getLayerCount(); ++i) {
        WaveformLayer *existing = qobject_cast<WaveformLayer *>
            (m_pane->getLayer(i));
        if (existing && existing->getModel() == m_fileModel) {
            cerr << "recording existing waveform layer (matching our file model)" << endl;
            m_layers[Audio] = existing;
            // A session saves the colour with the layer, faded or not
            // as it was then; it is to be what it is now
            existing->setBaseColour(getWaveformColour());
            return "";
        }
    }

    WaveformLayer *waveform = nullptr;

    if (m_colorScheme == SecondaryColors) {
        // The secondary analyser's file model is NOT the document main model,
        // so createMainModelLayer would show the wrong (reference) audio.
        // Instead create a layer directly and associate it with our model.
        // The model must already have been registered with the document via
        // addNonDerivedModel (done in MainWindow::setupSingingTrackAnalyser).
        Layer *raw = m_document->createLayer(LayerFactory::Waveform);
        waveform = qobject_cast<WaveformLayer *>(raw);
        if (waveform) {
            m_document->setModel(waveform, m_fileModel);
        }
    } else {
        waveform = qobject_cast<WaveformLayer *>
            (m_document->createMainModelLayer(LayerFactory::Waveform));
    }

    if (!waveform) {
        return tr("Internal error: could not create waveform layer");
    }

    waveform->setMiddleLineHeight(0.9);
    waveform->setShowMeans(false); // too small & pale for this
    waveform->setBaseColour(getWaveformColour());
    // The reference plays on the left and its pitch and notes on the
    // right, as upstream Tony has it, until the user pans them.  A take
    // is listened back to for how the voice sounds, has no pan control,
    // and its pitch and notes are silent: it plays centred, in both ears
    auto params = waveform->getPlayParameters();
    if (params) {
        params->setPlayPan(m_colorScheme == SecondaryColors ? 0 : -1);
        params->setPlayGain(1);
    }
    
    m_document->attachLayerToView(m_pane, waveform);

    m_layers[Audio] = waveform;
    return "";
}

int
Analyser::getWaveformColour() const
{
    ColourDatabase *cdb = ColourDatabase::getInstance();
    int colour = -1;
    if (m_waveformFaded) colour = cdb->getColourIndex(tr("Pale Grey"));
    // MainWindow names the colours; without that one, grey will do
    if (colour < 0) colour = cdb->getColourIndex(tr("Grey"));
    return colour;
}

void
Analyser::setWaveformFaded(bool faded)
{
    m_waveformFaded = faded;

    // Straight on the layer, which only repaints: no command, no
    // modified flag, and no setting, which is for the user's own choices
    if (Layer *audio = m_layers[Audio]) {
        if (auto waveform = qobject_cast<WaveformLayer *>(audio)) {
            waveform->setBaseColour(getWaveformColour());
        }
    }
}

QString
Analyser::buildAnalysisTransforms(Transforms &transforms, bool voiceTracks)
{
    auto waveFileModel = ModelById::getAs<WaveFileModel>(m_fileModel);
    if (!waveFileModel) {
        return "Internal error: Analyser::buildAnalysisTransforms() called with no model present";
    }

    TransformFactory *tf = TransformFactory::getInstance();

    QString plugname = pyinPlugin;
    QString base = pyinBase;
    QString f0out = pyinPitchOutput;
    QString noteout = pyinNotesOutput;

    QString notFound = tr("Transform \"%1\" not found. Unable to analyse audio file.<br><br>Is the %2 Vamp plugin correctly installed?");
    if (!tf->haveTransform(base + f0out)) {
	return notFound.arg(base + f0out).arg(plugname);
    }
    if (!tf->haveTransform(base + noteout)) {
	return notFound.arg(base + noteout).arg(plugname);
    }

    const AnalysisSettings::Values options = getAnalysisOptions();

    bool precise = false, lowamp = true, onset = true, prune = true;

    std::map<QString, bool &> flags {
        { "precision-analysis", precise },
        { "lowamp-analysis", lowamp },
        { "onset-analysis", onset },
        { "prune-analysis", prune }
    };

    for (auto p: flags) {
        auto oi = options.find(p.first);
        if (oi != options.end()) {
            p.second = oi->second.toBool();
        } else {
            throw std::logic_error("Internal error: One or more analysis settings keys not found in map: check buildAnalysisTransforms and getAnalysisSettings");
        }
    }

    Transform t = tf->getDefaultTransformFor
        (base + f0out, waveFileModel->getSampleRate());
    t.setStepSize(analysisStepSize);
    t.setBlockSize(2048);

    if (precise) {
        cerr << "setting parameters for precise mode" << endl;
        t.setParameter("precisetime", 1);
    } else {
        cerr << "setting parameters for vague mode" << endl;
        t.setParameter("precisetime", 0);
    }

    if (lowamp) {
        cerr << "setting parameters for lowamp suppression" << endl;
        t.setParameter("lowampsuppression", 0.2f);
    } else {
        cerr << "setting parameters for no lowamp suppression" << endl;
        t.setParameter("lowampsuppression", 0.0f);
    }

    if (onset) {
        cerr << "setting parameters for increased onset sensitivity" << endl;
        t.setParameter("onsetsensitivity", 0.7f);
    } else {
        cerr << "setting parameters for non-increased onset sensitivity" << endl;
        t.setParameter("onsetsensitivity", 0.0f);
    }

    if (prune) {
        cerr << "setting parameters for duration pruning" << endl;
        t.setParameter("prunethresh", 0.1f);
    } else {
        cerr << "setting parameters for no duration pruning" << endl;
        t.setParameter("prunethresh", 0.0f);
    }

    // The reference is a song's vocals, often separated from a mix, with
    // harmonies, doubled parts and echoes, in which pYIN's own analysis
    // tracks the period two voices share, an octave or two below both,
    // and tracks the echo tails as if sung: the fork's parameters for
    // such vocals (docs/forks.md).  The singing is one clean voice, which
    // they would only cut a little short at the end of each note, and
    // whose lowest partials a small speaker may have lost (Calibrate
    // Audio's tones through a phone's): their harmonic salience tracks
    // the lowest partial left, where pYIN's own finds the period.  So its
    // analyser keeps pYIN's own (and so a take's ranged run,
    // analyseRange(), still gives what the whole-file run gives)
    if (m_colorScheme != SecondaryColors && !m_plainAnalysis) {
        t.setParameter("salmode", 1);
        t.setParameter("candidaterule", 1);
        t.setParameter("commonf0", 0.8f);
        t.setParameter("levelfloor", 13);
        t.setParameter("voicedfloor", 0.2f);
        t.setParameter("voicehold", 3);
        // where two or three voices sing, which one to follow
        t.setParameter("voicefollow", voiceToFollow(options));
    }

    // Each voice's track as well, from the same run, which costs a
    // second path for each voice the track does not follow (a quarter
    // to a third more time): a plugin from before the fork had them
    // makes none
    bool withVoices = voiceTracks && offersVoices();
    for (const QString &output : pyinVoiceOutputs) {
        if (!tf->haveTransform(base + output)) withVoices = false;
    }
    if (withVoices) {
        t.setParameter("voicetracks", 1);
    }

    transforms.push_back(t);

    t.setOutput(noteout);

    transforms.push_back(t);

    if (withVoices) {
        for (const QString &output : pyinVoiceOutputs) {
            t.setOutput(output);
            transforms.push_back(t);
        }
    }

    return "";
}

QString
Analyser::addAnalyses()
{
    auto waveFileModel = ModelById::getAs<WaveFileModel>(m_fileModel);
    if (!waveFileModel) {
        return "Internal error: Analyser::addAnalyses() called with no model present";
    }
    
    // As with the spectrogram above, if these layers exist we use them
    // rather than making another pair
    if (claimExistingAnalyses(true)) return "";

    Transforms transforms;
    QString error = buildAnalysisTransforms(transforms, true);
    if (error != "") return error;

    // What the layers made below are made with, for the session to
    // keep (claimed layers keep what the session that had them said)
    m_analysedWith = getAnalysisOptions();

    // A new analysis's voice tracks come from its own run
    clearVoiceTracks();

/*!!! we could have more than one pitch track...
    QString cx = "vamp:cepstral-pitchtracker:cepstral-pitchtracker:f0";
    if (tf->haveTransform(cx)) {
        Transform tx = tf->getDefaultTransformFor(cx);
        TimeValueLayer *lx = qobject_cast<TimeValueLayer *>
            (m_document->createDerivedLayer(tx, m_fileModel));
        lx->setVerticalScale(TimeValueLayer::AutoAlignScale);
        lx->setBaseColour(ColourDatabase::getInstance()->getColourIndex(tr("Bright Red")));
        m_document->addLayerToView(m_pane, lx);
    }
*/

    std::vector<Layer *> layers =
        m_document->createDerivedLayers(transforms, m_fileModel);

    // The layers come in the order of the transforms: the pitch track and
    // the notes, then the voices' tracks, which go into no view
    const int shown = 2;
    const bool withVoices = (int(transforms.size()) > shown &&
                             layers.size() == transforms.size());

    for (int i = 0; i < (int)layers.size(); ++i) {

        if (withVoices && i >= shown) break;

        FlexiNoteLayer *f = qobject_cast<FlexiNoteLayer *>(layers[i]);
        TimeValueLayer *t = qobject_cast<TimeValueLayer *>(layers[i]);
        
        if (f) m_layers[Notes] = f;
        if (t) m_layers[PitchTrack] = t;
        
        m_document->attachLayerToView(m_pane, layers[i]);
    }

    configureAnalysisLayers();
    connectAnalysisLayers();

    // The transform runs from the moment the document makes it, before
    // the layers above are given their models: one that finished in
    // between has said so to nobody. Looked at from the event loop, as
    // startVoiceRun() does, where its notices would have come
    QMetaObject::invokeMethod(this, [this]() {
        layerCompletionChanged({});
    }, Qt::QueuedConnection);

    if (withVoices) {
        startVoiceRun(std::vector<Layer *>(layers.begin() + shown, layers.end()));
    }

    return "";
}

QString
Analyser::addEmptyAnalyses()
{
    // The first recording of a take has no analysis to keep and none to
    // run: what it sings is analysed over its own range and merged into
    // the pitch track and notes of the take (spec 6.2, last paragraph),
    // which therefore have to exist, empty, first.  They are made here
    // rather than in MainWindow so that they are the same layers on the
    // same kind of model as a whole-file analysis leaves behind -- type,
    // resolution, units, colours, names, play parameters and the source
    // model that lets an analyser claim them again after a swap or a
    // session restore.
    auto waveFileModel = ModelById::getAs<WaveFileModel>(m_fileModel);
    if (!waveFileModel) {
        return "Internal error: Analyser::addEmptyAnalyses() called with no model present";
    }
    if (!m_document || !m_pane) {
        return "Internal error: Analyser::addEmptyAnalyses() called with no document or pane present";
    }

    // Nothing to do for a take that has them: the usual case
    if (m_layers[PitchTrack] && m_layers[Notes]) return "";

    // Half a pair is partial state from a failed analysis, and no use
    // to the merge either
    for (Component c : { PitchTrack, Notes }) {
        if (m_layers[c]) {
            m_document->removeLayerFromView(m_pane, m_layers[c]);
            m_layers[c] = nullptr;
        }
    }

    sv_samplerate_t rate = waveFileModel->getSampleRate();

    // The names a transform's output models are given
    // (ModelTransformerFactory::transformMultiple): they are what the
    // layer's presentation name and the session file show
    TransformFactory *tf = TransformFactory::getInstance();
    QString sourceName = waveFileModel->objectName();

    struct Wanted {
        Component component;
        LayerFactory::LayerType layerType;
        QString output;
    };

    const Wanted wanted[] = {
        { PitchTrack, LayerFactory::TimeValues, pyinPitchOutput },
        { Notes, LayerFactory::FlexiNotes, pyinNotesOutput }
    };

    for (const Wanted &w : wanted) {

        // The layer first: a model registered with the document is not
        // ours to release again (see the ownership rules in the dev doc),
        // so nothing is registered until there is a layer to hold it.
        // Not createEmptyLayer(): that makes a model of its own, on the
        // main model's sample rate and with a resolution of 1
        Layer *layer = m_document->createLayer(w.layerType);
        if (!layer) {
            return "Internal error: Analyser::addEmptyAnalyses() could not create a layer";
        }

        // One value per hop of the pitch track, notes with a duration
        // at the same resolution, both in Hz, as pYIN's outputs are
        // described.  Notified on add, which is the state a transform's
        // model is switched to when it completes; these are complete
        // from the start
        std::shared_ptr<Model> model;
        if (w.component == PitchTrack) {
            auto pitch = std::make_shared<SparseTimeValueModel>
                (rate, analysisStepSize, true);
            pitch->setScaleUnits("Hz");
            model = pitch;
        } else {
            auto notes = std::make_shared<NoteModel>
                (rate, analysisStepSize, true, NoteModel::FLEXI_NOTE);
            notes->setScaleUnits("Hz");
            model = notes;
        }

        QString transformName =
            tf->getTransformFriendlyName(pyinBase + w.output);
        if (sourceName != "" && transformName != "") {
            model->setObjectName(tr("%1: %2").arg(sourceName,
                                                  transformName));
        } else if (transformName != "") {
            model->setObjectName(transformName);
        }

        // The link a whole-file analysis makes by deriving the model
        // from the audio: it is what claimExistingAnalyses() looks for
        model->setSourceModel(m_fileModel);

        ModelId modelId = ModelById::add(model);
        m_document->addNonDerivedModel(modelId);

        m_document->setModel(layer, modelId);
        m_document->attachLayerToView(m_pane, layer);
        m_layers[w.component] = layer;
    }

    configureAnalysisLayers();
    connectAnalysisLayers();

    // As doAllAnalyses() does for the layers it has just made
    loadState(PitchTrack);
    loadState(Notes);
    silenceSecondaryAnalysisLayers();
    stackLayers();

    applyDisplayRatio();
    emit layersChanged();

    return "";
}

void
Analyser::configureAnalysisLayers()
{
    ColourDatabase *cdb = ColourDatabase::getInstance();

    // Choose colors based on color scheme:
    // Primary (reference/target track): Black pitch, Bright Blue notes
    // Secondary (singer/recording track): Orange pitch, Bright Purple notes
    QString pitchColour = (m_colorScheme == SecondaryColors)
        ? tr("Orange") : tr("Black");
    QString notesColour = (m_colorScheme == SecondaryColors)
        ? tr("Bright Purple") : tr("Bright Blue");

    TimeValueLayer *pitchLayer =
        qobject_cast<TimeValueLayer *>(m_layers[PitchTrack]);
    if (pitchLayer) {
        pitchLayer->setBaseColour(cdb->getColourIndex(pitchColour));
        auto params = pitchLayer->getPlayParameters();
        if (params) {
            params->setPlayPan(1);
            params->setPlayGain(0.5);
        }
    }

    FlexiNoteLayer *flexiNoteLayer =
        qobject_cast<FlexiNoteLayer *>(m_layers[Notes]);
    if (flexiNoteLayer) {
        flexiNoteLayer->setBaseColour(cdb->getColourIndex(notesColour));
        auto params = flexiNoteLayer->getPlayParameters();
        if (params) {
            params->setPlayPan(1);
            params->setPlayGain(0.5);
        }
    }
}

void
Analyser::silenceSecondaryAnalysisLayers()
{
    // The secondary analyser's pitch and note tracks are visual-only (there is
    // no UI toggle to control their audibility, and sonifying two pitch/note
    // tracks at once is confusing).  Mute them directly — do NOT call
    // setAudible(), which would also write the mute to the settings as if
    // the user had asked for it.
    if (m_colorScheme != SecondaryColors) return;

    for (Component c : { PitchTrack, Notes }) {
        if (m_layers[c]) {
            auto params = m_layers[c]->getPlayParameters();
            if (params) params->setPlayAudible(false);
        }
    }
}

bool
Analyser::claimExistingAnalyses(bool removeMismatched)
{
    // Accept a layer only if its source model is our file model (or the
    // layer is on our file model itself).  When two analysers share a
    // pane (dual-track mode), each must claim only its own layers, not
    // those of the other analyser.
    TimeValueLayer *existingPitch = 0;
    FlexiNoteLayer *existingNotes = 0;
    for (int i = 0; i < m_pane->getLayerCount(); ++i) {
        if (!existingPitch) {
            TimeValueLayer *tvl =
                qobject_cast<TimeValueLayer *>(m_pane->getLayer(i));
            if (tvl) {
                auto model = ModelById::get(tvl->getModel());
                if (model && (tvl->getModel() == m_fileModel ||
                              model->getSourceModel() == m_fileModel)) {
                    existingPitch = tvl;
                }
            }
        }
        if (!existingNotes) {
            FlexiNoteLayer *fnl =
                qobject_cast<FlexiNoteLayer *>(m_pane->getLayer(i));
            if (fnl) {
                auto model = ModelById::get(fnl->getModel());
                if (model && (fnl->getModel() == m_fileModel ||
                              model->getSourceModel() == m_fileModel)) {
                    existingNotes = fnl;
                }
            }
        }
    }

    if (existingPitch && existingNotes) {
        cerr << "recording existing pitch and notes layers (matching our file model)" << endl;
        m_layers[PitchTrack] = existingPitch;
        m_layers[Notes] = existingNotes;
        connectAnalysisLayers();
        return true;
    }

    if (removeMismatched) {
        // Half a pair is partial state from a previous failed analysis
        // run, and the caller is about to make the pair itself
        if (existingPitch) {
            m_document->removeLayerFromView(m_pane, existingPitch);
            m_layers[PitchTrack] = 0;
        }
        if (existingNotes) {
            m_document->removeLayerFromView(m_pane, existingNotes);
            m_layers[Notes] = 0;
        }
    }

    return false;
}

void
Analyser::connectAnalysisLayers()
{
    // Claimed layers need these as much as ones we made ourselves: the
    // analyser they belonged to before is gone, and with it its
    // connections.  Unique, because an analyser handed the same layers
    // twice would otherwise hear each signal twice.  By member pointer
    // where the arguments are sv types: moc records this class's slots
    // as taking sv::ModelId and sv::sv_frame_t, and whether a SLOT()
    // string saying ModelId matches that depends on the Qt version (6.4
    // says "No such slot")
    if (auto pitchLayer = qobject_cast<TimeValueLayer *>(m_layers[PitchTrack])) {
        connect(pitchLayer, &Layer::modelCompletionChanged,
                this, &Analyser::layerCompletionChanged,
                Qt::UniqueConnection);
    }

    if (auto noteLayer = qobject_cast<FlexiNoteLayer *>(m_layers[Notes])) {
        connect(noteLayer, &Layer::modelCompletionChanged,
                this, &Analyser::layerCompletionChanged,
                Qt::UniqueConnection);
        connect(noteLayer, &FlexiNoteLayer::reAnalyseRegion,
                this, &Analyser::reAnalyseRegion,
                Qt::UniqueConnection);
        connect(noteLayer, SIGNAL(materialiseReAnalysis()),
                this, SLOT(materialiseReAnalysis()),
                Qt::UniqueConnection);
    }
}

void
Analyser::reAnalyseRegion(sv_frame_t frame0, sv_frame_t frame1, float freq0, float freq1)
{
    cerr << "Analyser::reAnalyseRegion(" << frame0 << ", " << frame1
         << ", " << freq0 << ", " << freq1 << ")" << endl;
    showPitchCandidates(true);
    (void)reAnalyseSelection(Selection(frame0, frame1),
                             FrequencyRange(freq0, freq1));
}

void
Analyser::materialiseReAnalysis()
{
    // The end of a note's drag: the constrained re-analysis it started
    // has one candidate, which goes in whether above or below
    if (m_reAnalysingSelection.isEmpty()) return;
    if (m_reAnalysisCandidates.empty()) return;
    chooseCandidate(m_reAnalysingSelection, 0);
}

QString
Analyser::reAnalyseSelection(Selection sel, FrequencyRange range)
{
    QMutexLocker locker(&m_asyncMutex);

    auto waveFileModel = ModelById::getAs<WaveFileModel>(m_fileModel);
    if (!waveFileModel) {
        return "Internal error: Analyser::reAnalyseSelection() called with no model present";
    }
    
    if (!m_reAnalysingSelection.isEmpty()) {
        if (sel == m_reAnalysingSelection && range == m_reAnalysingRange) {
            cerr << "selection & range are same as current analysis, ignoring" << endl;
            return "";
        }
    }

    if (sel.isEmpty()) return "";

    // What is still on its way is of no use now. A cancelled creation
    // still reports back, with layers that have no models, and
    // layersCreated() deletes them as unwanted
    if (m_currentAsyncHandle) {
        m_document->cancelAsyncLayerCreation(m_currentAsyncHandle);
        m_currentAsyncHandle = 0;
    }

    if (!m_reAnalysisCandidates.empty()) {
        discardPitchCandidates();
    }

    m_reAnalysingSelection = sel;
    m_reAnalysingRange = range;
    m_reAnalysisDone = false;

    m_preAnalysis = Clipboard();
    Layer *myLayer = m_layers[PitchTrack];
    if (myLayer) {
        myLayer->copy(m_pane, sel, m_preAnalysis);
    }

    if (!range.isConstrained() && offersVoices()) {
        // Cut from the voice tracks, at once; or, if they are still
        // being made, when they are (voiceTracksCompletionChanged())
        makeVoiceCandidates();
        return "";
    }

    TransformFactory *tf = TransformFactory::getInstance();
    
    QString plugname1 = "pYIN";
    QString plugname2 = "CHP";

    QString base = "vamp:pyin:localcandidatepyin:";
    QString out = "pitchtrackcandidates";

    if (range.isConstrained()) {
        base = "vamp:chp:constrainedharmonicpeak:";
        out = "peak";
    }

    Transforms transforms;

    QString notFound = tr("Transform \"%1\" not found. Unable to perform interactive analysis.<br><br>Are the %2 and %3 Vamp plugins correctly installed?");
    if (!tf->haveTransform(base + out)) {
        // Finished, with no candidates: nothing is to wait for them
        m_reAnalysisDone = true;
	return notFound.arg(base + out).arg(plugname1).arg(plugname2);
    }

    Transform t = tf->getDefaultTransformFor
        (base + out, waveFileModel->getSampleRate());
    t.setStepSize(256);
    t.setBlockSize(2048);

    if (range.isConstrained()) {
        t.setParameter("minfreq", float(range.min));
        t.setParameter("maxfreq", float(range.max));
        t.setBlockSize(4096);
    }

    // get time stamps that align with the 256-sample grid of the original extraction
    const sv_frame_t grid = 256;
    sv_frame_t startSample = (sel.getStartFrame() / grid) * grid;
    if (startSample < sel.getStartFrame()) startSample += grid;
    sv_frame_t endSample = (sel.getEndFrame() / grid) * grid;
    if (endSample < sel.getEndFrame()) endSample += grid;
    if (!range.isConstrained()) {
        startSample -= 4*grid; // 4*256 is for 4 frames offset due to timestamp shift
        endSample   -= 4*grid;
    } else {
        endSample   -= 9*grid; // MM says: not sure what the CHP plugin does there
    }
    RealTime start = RealTime::frame2RealTime(startSample, waveFileModel->getSampleRate()); 
    RealTime end = RealTime::frame2RealTime(endSample, waveFileModel->getSampleRate());

    RealTime duration;

    if (sel.getEndFrame() > sel.getStartFrame()) {
        duration = end - start;
    }

    cerr << "Analyser::reAnalyseSelection: start " << start << " end " << end << " original selection start " << sel.getStartFrame() << " end " << sel.getEndFrame() << " duration " << duration << endl;

    if (duration <= RealTime::zeroTime) {
        cerr << "Analyser::reAnalyseSelection: duration <= 0, not analysing" << endl;
        m_reAnalysisDone = true;
        return "";
    }
    
    t.setStartTime(start);
    t.setDuration(duration);

    transforms.push_back(t);
    
    m_currentAsyncHandle =
        m_document->createDerivedLayersAsync(transforms, m_fileModel, this);

    return "";
}

bool
Analyser::offersVoices() const
{
    return m_colorScheme != SecondaryColors && !m_plainAnalysis;
}

void
Analyser::makeVoiceCandidates()
{
    if (m_reAnalysingSelection.isEmpty() || !haveVoiceTracks()) return;
    auto waveFileModel = ModelById::getAs<WaveFileModel>(m_fileModel);
    if (!waveFileModel || !m_document || !m_pane) return;

    const Selection sel = m_reAnalysingSelection;
    const sv_samplerate_t rate = waveFileModel->getSampleRate();

    // Each voice's track within the selection, the lower and the higher
    // first: where one of them is the same line there as the strongest,
    // it is the one kept (PitchCandidates::distinct() keeps the first of
    // a line). The strongest's may have left it for a moment, for the
    // other voice, where the two agree on all but a tenth of the frames
    const VoiceTracks::Voice order[] = {
        VoiceTracks::Lower, VoiceTracks::Higher, VoiceTracks::Strongest
    };
    std::vector<PitchCandidates::Track> tracks;
    for (VoiceTracks::Voice voice : order) {
        PitchCandidates::Track track;
        for (const VoiceTracks::Point &p : m_voiceTracks.within
                 (voice, sel.getStartFrame(), sel.getEndFrame())) {
            track.push_back({ p.frame, p.hz });
        }
        tracks.push_back(track);
    }

    // Drawn a quarter of a second past the selection each side, for
    // what leads into it and out of it: only what lies within it goes
    // into the pitch track (chooseCandidate())
    const sv_frame_t margin = sv_frame_t(rate / 4);

    for (int index : PitchCandidates::distinct(tracks)) {

        // A layer and model of our own, as addEmptyAnalyses() makes
        // them, but on no source model: claimExistingAnalyses() is not
        // to take it for a pitch track
        Layer *layer = m_document->createLayer(LayerFactory::TimeValues);
        TimeValueLayer *t = qobject_cast<TimeValueLayer *>(layer);
        if (!t) {
            if (layer) m_document->deleteLayer(layer, true);
            continue;
        }
        auto model = std::make_shared<SparseTimeValueModel>
            (rate, analysisStepSize, true);
        model->setScaleUnits("Hz");
        for (const VoiceTracks::Point &p : m_voiceTracks.within
                 (order[index], sel.getStartFrame() - margin,
                  sel.getEndFrame() + margin)) {
            model->add(Event(p.frame, float(p.hz), ""));
        }
        ModelId modelId = ModelById::add(model);
        m_document->addNonDerivedModel(modelId);
        m_document->setModel(t, modelId);
        adoptCandidate(t);
    }

    m_reAnalysisDone = true;

    bool show = m_candidatesVisible;
    m_candidatesVisible = !show; // to ensure the following takes effect
    showPitchCandidates(show);

    applyDisplayRatio();
    emit layersChanged();
    emit pitchCandidatesReady();
}

void
Analyser::adoptCandidate(TimeValueLayer *t)
{
    // Like every layer of our own, a candidate makes no undo commands.
    // An undo could otherwise take it out of the pane while it stays on
    // our list, and removing it again later left a command holding a
    // layer already deleted. Nor is it saved: it is of a selection, and
    // a session claiming it would have two pitch tracks
    auto params = t->getPlayParameters();
    if (params) {
        params->setPlayAudible(false);
    }
    t->setBaseColour
        (ColourDatabase::getInstance()->getColourIndex(tr("Bright Orange")));
    t->setPresentationName("candidate");
    t->setSavedInSession(false);
    t->setDisplayRatio(m_displayRatio);
    m_document->attachLayerToView(m_pane, t);
    m_reAnalysisCandidates.push_back(t);
}

void
Analyser::startVoiceRun(const std::vector<Layer *> &layers)
{
    m_voiceLayers = layers;

    // By member pointer, as in connectAnalysisLayers(): emitted on the
    // transform's thread, so delivered here queued
    for (Layer *layer : m_voiceLayers) {
        auto model = ModelById::get(layer->getModel());
        if (!model) continue;
        connect(model.get(), &Model::completionChanged,
                this, &Analyser::voiceTracksCompletionChanged);
    }

    // A run over a short file may have finished already, and says so no
    // more. Looked at from the event loop, as analyseRange() does
    QMetaObject::invokeMethod(this, [this]() {
        voiceTracksCompletionChanged({});
    }, Qt::QueuedConnection);
}

void
Analyser::voiceTracksCompletionChanged(ModelId)
{
    if (m_voiceLayers.empty()) return;

    // A transform sets its outputs' completion to 100 whether it ran to
    // the end or was abandoned, but an abandoned one has been discarded
    // (discardVoiceRun()), so all three at 100 is a result
    std::vector<std::shared_ptr<SparseTimeValueModel>> models;
    for (Layer *layer : m_voiceLayers) {
        auto model = layer ?
            ModelById::getAs<SparseTimeValueModel>(layer->getModel()) : nullptr;
        if (!model) {
            cerr << "Analyser::voiceTracksCompletionChanged: a voice's "
                 << "track has gone, making none" << endl;
            discardVoiceRun();
            return;
        }
        if (!model->isReady()) return;
        models.push_back(model);
    }

    VoiceTracks tracks;
    for (int v = 0; v < VoiceTracks::voiceCount; ++v) {
        VoiceTracks::Track points;
        for (const Event &e : models[v]->getAllEvents()) {
            points.push_back({ e.getFrame(), double(e.getValue()) });
        }
        tracks.set(VoiceTracks::Voice(v), points);
    }

    // Finished, so nothing to cancel: the layers only go, and with them
    // their models
    std::vector<Layer *> done;
    done.swap(m_voiceLayers);
    for (Layer *layer : done) {
        if (m_document) m_document->deleteLayer(layer, true);
    }

    m_voiceTracks = tracks;
    cerr << "Analyser::voiceTracksCompletionChanged: the voice tracks are "
         << "made: " << tracks.get(VoiceTracks::Strongest).size() << ", "
         << tracks.get(VoiceTracks::Lower).size() << " and "
         << tracks.get(VoiceTracks::Higher).size() << " voiced frames" << endl;
    emit voiceTracksChanged();

    // A selection made while they were being made has its candidates now
    if (!m_reAnalysingSelection.isEmpty() && !m_reAnalysisDone &&
        !m_reAnalysingRange.isConstrained()) {
        makeVoiceCandidates();
    }
}

void
Analyser::discardVoiceRun()
{
    if (m_voiceLayers.empty()) return;

    // Cleared before anything is cancelled or deleted, as in
    // discardRangedAnalysis(): a completion that arrives from the
    // transform finds no run to finish
    std::vector<Layer *> doomed;
    doomed.swap(m_voiceLayers);

    // Before the models are released: see cancelAnalyses()
    auto mtf = ModelTransformerFactory::getInstance();
    for (Layer *layer : doomed) {
        if (!layer) continue;
        ModelId modelId = layer->getModel();
        if (!modelId.isNone()) mtf->cancel(modelId);
    }

    for (Layer *layer : doomed) {
        if (layer && m_document) m_document->deleteLayer(layer, true);
    }
}

void
Analyser::clearVoiceTracks()
{
    discardVoiceRun();
    bool had = m_voiceTracks.isComplete();
    m_voiceTracks.clear();
    if (had) emit voiceTracksChanged();
}

void
Analyser::setVoiceTracks(const VoiceTracks &tracks)
{
    discardVoiceRun();
    m_voiceTracks = tracks;
    emit voiceTracksChanged();
}

QString
Analyser::analyseVoiceTracks()
{
    if (!offersVoices() || haveVoiceTracks() || isMakingVoiceTracks()) {
        return "";
    }
    if (!m_document || !m_layers[PitchTrack]) return "";

    Transforms transforms;
    QString error = buildAnalysisTransforms(transforms, true);
    if (error != "") return error;

    // The voices' outputs alone: the pitch track and notes are the
    // session's, edits and all
    const int shown = 2;
    if (int(transforms.size()) <= shown) return "";
    Transforms voices(transforms.begin() + shown, transforms.end());

    std::vector<Layer *> layers =
        m_document->createDerivedLayers(voices, m_fileModel);
    if (layers.size() != voices.size()) {
        for (Layer *layer : layers) m_document->deleteLayer(layer, true);
        return tr("Transform \"pYIN\" did not run correctly (no voice tracks)");
    }

    cerr << "Analyser::analyseVoiceTracks: making the voice tracks of a "
         << "pitch track analysed without them" << endl;
    startVoiceRun(layers);
    return "";
}

void
Analyser::chooseVoice(Selection sel, VoiceTracks::Voice voice)
{
    if (!haveVoiceTracks()) return;

    Layer *pitchTrack = m_layers[PitchTrack];
    if (!pitchTrack) return;

    Clipboard clip;
    for (const VoiceTracks::Point &p : m_voiceTracks.within
             (voice, sel.getStartFrame(), sel.getEndFrame())) {
        clip.addPoint(Event(p.frame, float(p.hz), ""));
    }
    pitchTrack->deleteSelection(sel);
    pitchTrack->paste(m_pane, clip, 0, false);

    stackLayers();
}

QString
Analyser::analyseRange(sv_frame_t start, sv_frame_t end,
                       sv_frame_t clipStart, sv_frame_t clipEnd,
                       double voiceThreshold)
{
    auto waveFileModel = ModelById::getAs<WaveFileModel>(m_fileModel);
    if (!waveFileModel) {
        return "Internal error: Analyser::analyseRange() called with no model present";
    }
    if (!m_document || !m_pane) {
        return "Internal error: Analyser::analyseRange() called with no document or pane present";
    }
    if (!m_layers[PitchTrack] || !m_layers[Notes]) {
        return "Internal error: Analyser::analyseRange() called with no pitch track and notes to merge into";
    }

    // One at a time.  A second call means the audio under us has been
    // replaced again, so the first run's result is of no use to anyone
    discardRangedAnalysis();

    // ... and neither is what the merge before it changed
    m_rangedPitchChange = TakeEvents::Change();
    m_rangedNotesChange = TakeEvents::Change();

    sv_samplerate_t rate = waveFileModel->getSampleRate();

    if (clipStart < 0) clipStart = 0;

    if (waveFileModel->isReady()) {
        sv_frame_t fileEnd = waveFileModel->getEndFrame();
        if (clipEnd < 0 || clipEnd > fileEnd) clipEnd = fileEnd;
    } else if (clipEnd < 0) {
        // A file that is still being decoded reports a frame count that
        // is still growing, so it cannot say where its end is; the
        // caller has not said either.  Whatever is asked for, the run
        // stops at the end of the file, and the transform waits for the
        // model before it reads any of it
        clipEnd = end;
    }

    if (start < clipStart) start = clipStart;
    if (end > clipEnd) end = clipEnd;
    if (end <= start) return "";

    // Half a second of context on each side, so that a note at an edge
    // is found whole -- but never outside the material the caller says
    // is there to analyse (the take's coverage)
    sv_frame_t margin = sv_frame_t(rate / 2);
    bool clippedStart = (start - margin < clipStart);
    bool clippedEnd = (end + margin > clipEnd);
    sv_frame_t from = std::max(clipStart, start - margin);
    sv_frame_t to = std::min(clipEnd, end + margin);

    // Aligned to the 256-frame grid, as reAnalyseSelection() does. The
    // step size is the grid a whole-file run's results sit on, and the
    // notes of a ranged run are placed relative to its first block (see
    // mergeRangedAnalysis()), so only a start on the grid puts them
    // where a whole-file run would have put them
    const sv_frame_t grid = analysisStepSize;
    from = (from / grid) * grid;
    to = ((to + grid - 1) / grid) * grid;
    if (to <= from) return "";

    Transforms transforms;
    QString error = buildAnalysisTransforms(transforms);
    if (error != "") return error;

    RealTime startTime = RealTime::frame2RealTime(from, rate);
    RealTime duration = RealTime::frame2RealTime(to - from, rate);

    for (Transform &t : transforms) {
        t.setStartTime(startTime);
        t.setDuration(duration);
    }

    cerr << "Analyser::analyseRange: " << start << " to " << end
         << ", widened and aligned to " << from << " to " << to
         << " (clip " << clipStart << " to " << clipEnd << ")" << endl;

    // The temporary layers are registered with the document, so that
    // deleting them releases their models, but they go into no view
    std::vector<Layer *> layers =
        m_document->createDerivedLayers(transforms, m_fileModel);

    for (Layer *layer : layers) {
        m_rangedLayers.push_back(layer);
        ModelId id = layer->getModel();
        // By model and not by layer type: all we want is the events
        if (ModelById::getAs<NoteModel>(id)) {
            m_rangedNotesModel = id;
        } else if (ModelById::getAs<SparseTimeValueModel>(id)) {
            m_rangedPitchModel = id;
        }
    }

    if (m_rangedPitchModel.isNone() || m_rangedNotesModel.isNone()) {
        discardRangedAnalysis();
        return tr("Transform \"pYIN\" did not run correctly (no pitch track and notes for the range)");
    }

    m_rangedStart = from;
    m_rangedEnd = to;

    // Only the middle of the run is merged (see mergeRangedAnalysis()):
    // half the margin on each side of the range asked for, so that the
    // run keeps a quarter of a second of its own context on each side
    // that nothing is taken from. Where the run stopped at the edge of
    // the caller's coverage there is no context to keep -- nothing but
    // silence beyond -- and the window reaches that edge
    m_rangedMergeStart = clippedStart ? from : std::max(from, start - margin/2);
    m_rangedMergeEnd = clippedEnd ? to : std::min(to, end + margin/2);
    m_rangedClippedEnd = clippedEnd;

    // The gate measures the frames pYIN compared for each result, which
    // begin a quarter of a block before its stamp in either timing
    // (VoiceGate::windowOffset()), in the blocks of the transform the run
    // was built with
    const Transform &built = transforms.front();
    const int windowOffset = VoiceGate::windowOffset(built.getBlockSize());
    m_rangedGate = VoiceGate(voiceThreshold, windowOffset,
                             built.getStepSize(), built.getBlockSize() / 2);
    if (m_rangedGate.isOn()) {
        cerr << "Analyser::analyseRange: gated at a voice threshold of "
             << voiceThreshold << " dBFS, measured from " << windowOffset
             << " frames before each stamp" << endl;
    }

    for (ModelId id : { m_rangedPitchModel, m_rangedNotesModel }) {
        auto model = ModelById::get(id);
        if (!model) continue;
        // Emitted on the transform's own thread, so delivered here as a
        // queued call: the merge happens on this thread like any other.
        // By member pointer, as in connectAnalysisLayers()
        connect(model.get(), &Model::completionChanged,
                this, &Analyser::rangedAnalysisCompletionChanged);
    }

    // createDerivedLayers() returns only once the transform has set both
    // outputs' completion to 0, so no signal can have been missed above.
    // A very short range could have finished by now all the same.  It is
    // looked at from the event loop, not here: then the caller always
    // finds the range being analysed when this returns, whether pYIN took
    // a second or was done within the call, and waits for the merge the
    // same way.  (It was done within the call often enough, on a quiet
    // machine, to make tests of what happens during an analysis fail.)
    QMetaObject::invokeMethod(this, [this]() {
        rangedAnalysisCompletionChanged({});
    }, Qt::QueuedConnection);

    return "";
}

void
Analyser::rangedAnalysisCompletionChanged(ModelId)
{
    if (m_rangedLayers.empty()) return;

    auto newPitch = ModelById::getAs<SparseTimeValueModel>(m_rangedPitchModel);
    auto newNotes = ModelById::getAs<NoteModel>(m_rangedNotesModel);

    if (!newPitch || !newNotes) {
        cerr << "Analyser::rangedAnalysisCompletionChanged: a temporary model "
             << "has gone, merging nothing" << endl;
        discardRangedAnalysis();
        return;
    }

    // A transform sets its outputs' completion to 100 whether it ran to
    // the end or was abandoned, but an abandoned one is cancelled and
    // discarded from here (see discardRangedAnalysis()), so completion
    // at 100 in both means a result
    if (!newPitch->isReady() || !newNotes->isReady()) return;

    // Finished, but a test is holding it (setRangedMergeHeld()); never
    // so in the application
    if (m_rangedMergeHeld) return;

    mergeRangedAnalysis();
}

void
Analyser::setRangedMergeHeld(bool held)
{
    m_rangedMergeHeld = held;

    // A run that finished while held gets no second completion signal:
    // look now, as that signal would have
    if (!held) rangedAnalysisCompletionChanged({});
}

void
Analyser::mergeRangedAnalysis()
{
    auto newPitch = ModelById::getAs<SparseTimeValueModel>(m_rangedPitchModel);
    auto newNotes = ModelById::getAs<NoteModel>(m_rangedNotesModel);

    auto pitch = m_layers[PitchTrack] ?
        ModelById::getAs<SparseTimeValueModel>(m_layers[PitchTrack]->getModel()) :
        nullptr;
    auto notes = m_layers[Notes] ?
        ModelById::getAs<NoteModel>(m_layers[Notes]->getModel()) : nullptr;

    if (!newPitch || !newNotes || !pitch || !notes) {
        cerr << "Analyser::mergeRangedAnalysis: a model has gone, "
             << "merging nothing" << endl;
        discardRangedAnalysis();
        return;
    }

    EventVector newPitchEvents = newPitch->getAllEvents();
    EventVector newNoteEvents;

    // The time-stamp question of spec section 11, settled by
    // TestSingingAnalysis::ranged_matches_whole_file: the smoothed pitch
    // track needs no correction, because it is a fixed-sample-rate
    // output and the host rounds each feature to the nearest multiple of
    // the step size of the whole file.  The notes output is
    // variable-sample-rate, and pYIN times a note by its frame number
    // *within this run* (PYinVamp::addNoteFeatures()), so for a run that
    // did not start at the beginning of the file the notes come back
    // shifted to near zero
    for (const Event &e : newNotes->getAllEvents()) {
        newNoteEvents.push_back(e.withFrame(e.getFrame() + m_rangedStart));
    }

    // What the merge replaces is not the whole run but the window W in
    // the middle of it (analyseRange() works it out).  The run's own
    // ends are where pYIN has least context, and it cannot stamp its
    // first two hops at all, so what it says there is worse than what
    // the models hold already -- which, for audio that has not changed,
    // is the answer of a whole-file run
    sv_frame_t wFrom = m_rangedMergeStart;
    sv_frame_t pitchTo = m_rangedMergeEnd, noteTo = m_rangedMergeEnd;

    // The exception is an end of the run that stopped at the edge of the
    // caller's coverage: nothing is kept beyond it, so the window takes
    // in whatever the run stamped past it.  pYIN stamps a block a
    // quarter of a block in (two hops here), so the last events of a run
    // lie a little past its end
    if (m_rangedClippedEnd) {
        if (!newPitchEvents.empty()) {
            pitchTo = std::max(pitchTo, newPitchEvents.back().getFrame() + 1);
        }
        for (const Event &e : newNoteEvents) {
            noteTo = std::max(noteTo, e.getFrame() + 1);
        }
    }

    cerr << "Analyser::mergeRangedAnalysis: " << newPitchEvents.size()
         << " pitch event(s) and " << newNoteEvents.size() << " note(s) from "
         << m_rangedStart << " to " << m_rangedEnd << "; merging pitch in "
         << wFrom << " to " << pitchTo << ", notes in " << wFrom << " to "
         << noteTo << endl;

    // The voice threshold: what was found where the singing was not loud
    // enough goes before anything is merged, so that the notes' edges
    // below are worked out from what was, and the undo record is of what
    // was merged.  Not before the window's far end is worked out, above:
    // that is where the run stamped, loud or not, and a run whose last
    // hops are quiet still replaces what the models hold out to there
    if (m_rangedGate.isOn()) {
        gateRangedEvents(newPitchEvents, newNoteEvents);
    }

    // Every remove and add is noted as it is made: the two changes
    // together are what an undo of the recording this analysis belongs to
    // has to reverse (getRangedPitchChange())
    m_rangedPitchChange = TakeEvents::Change();
    m_rangedNotesChange = TakeEvents::Change();

    for (const Event &e :
             pitch->getEventsStartingWithin(wFrom, pitchTo - wFrom)) {
        pitch->remove(e);
        m_rangedPitchChange.removed.push_back(e);
    }
    // pYIN in fixed-lag mode (the default, and what we run) stamps one
    // frame of every run twice: the last frame that process() emits is
    // emitted again as the first of getRemainingFeatures(), 100 hops
    // before the end of the run.  A whole-file run has the same double
    // frame near the end of the file, where it does no harm, but a ranged
    // run puts it in the middle of the merge window, so drop it here
    sv_frame_t lastAdded = -1;
    for (const Event &e : newPitchEvents) {
        if (e.getFrame() >= wFrom && e.getFrame() < pitchTo &&
            e.getFrame() != lastAdded) {
            pitch->add(e);
            m_rangedPitchChange.added.push_back(e);
            lastAdded = e.getFrame();
        }
    }

    // Notes go by their onset: the new notes that begin in the window
    // replace the old ones that begin in it
    EventVector adding;
    for (const Event &e : newNoteEvents) {
        if (e.getFrame() >= wFrom && e.getFrame() < noteTo) {
            adding.push_back(e);
        }
    }

    EventVector oldNotes = notes->getAllEvents();

    // The first of the new notes, and the first old note that begins at
    // or after the window: the two notes the window's edges can run into
    sv_frame_t firstAdded = adding.empty() ? -1 : adding.front().getFrame();
    sv_frame_t nextOldOnset = -1;
    for (const Event &e : oldNotes) {
        if (e.getFrame() >= noteTo) {
            nextOldOnset = e.getFrame();
            break;
        }
    }

    // The end of an old note that carries on past the end of the run.
    // The run had to stop singing that note where it stopped listening,
    // and the audio out there has not changed, so the old note is the
    // one that knows where it really ends.  Not where the run's end is
    // the edge of the coverage: there is nothing beyond that but
    // silence, and no old note to believe
    sv_frame_t endBeyondRun = -1;
    if (!m_rangedClippedEnd) {
        for (const Event &e : oldNotes) {
            if (e.getFrame() < m_rangedEnd &&
                e.getFrame() + e.getDuration() > m_rangedEnd) {
                endBeyondRun = e.getFrame() + e.getDuration();
                break;
            }
        }
    }

    // Where a new note of the run ends in the models
    auto newNoteEnd = [&](const Event &e) {
        sv_frame_t end = e.getFrame() + e.getDuration();
        // A note that the end of the run cut off goes on to where the
        // old note it belongs to ended.  A few hops of slack: the run's
        // last note ends within a block or so of where it stopped
        if (endBeyondRun > 0) {
            sv_frame_t slack = 4 * analysisStepSize;
            if (end > m_rangedEnd - slack && end < m_rangedEnd + slack &&
                endBeyondRun > end) {
                end = endBeyondRun;
            }
        }
        // The far edge the same way round: an old note that begins at or
        // after the window keeps its onset, and a new note that would run
        // over it is cut back
        if (nextOldOnset > e.getFrame() && end > nextOldOnset) {
            end = nextOldOnset;
        }
        return end;
    };

    // The new note sounding where the window begins.  It began before
    // the window, so it is not added, but the audio there has not
    // changed: an old note sounding at the same frame is the same note,
    // and the run knows better where it ends
    sv_frame_t carriedEnd = -1;
    for (const Event &e : newNoteEvents) {
        if (e.getFrame() < wFrom && e.getFrame() + e.getDuration() > wFrom) {
            carriedEnd = newNoteEnd(e);
            break;
        }
    }

    for (const Event &e : oldNotes) {
        sv_frame_t f = e.getFrame();
        if (f >= wFrom && f < noteTo) {
            notes->remove(e);
            m_rangedNotesChange.removed.push_back(e);
            continue;
        }
        if (f >= wFrom) continue;

        // A note that runs into the window from before it keeps its
        // onset.  If it also ends inside the window, where it ends is the
        // run's to say: it takes the end of the new note sounding at the
        // start of the window, so that a note held across the start of a
        // punch-in is one note, not the old one stopping where the old
        // recording did.  One that runs on past the window keeps its end,
        // in audio that has not changed.  Either way it is cut back to the
        // onset of a new note that starts inside it
        sv_frame_t end = f + e.getDuration();
        sv_frame_t to = end;
        if (carriedEnd > 0 && end > wFrom && end < noteTo) {
            to = carriedEnd;
        }
        if (firstAdded >= 0 && to > firstAdded) {
            to = firstAdded;
        }
        if (to != end) {
            notes->remove(e);
            notes->add(e.withDuration(to - f));
            m_rangedNotesChange.removed.push_back(e);
            m_rangedNotesChange.added.push_back(e.withDuration(to - f));
        }
    }
    for (Event e : adding) {
        e = e.withDuration(newNoteEnd(e) - e.getFrame());
        notes->add(e);
        m_rangedNotesChange.added.push_back(e);
    }

    // The events went straight into the models, as a transform's do, with
    // no command of their own.  What the merge changed is remembered
    // instead, for the command of the recording that asked for it: that
    // one command undoes the splice and the analysis of it together
    discardRangedAnalysis();

    emit rangedAnalysisMerged();
    emit initialAnalysisCompleted();
}

void
Analyser::gateRangedEvents(EventVector &pitch, EventVector &notes) const
{
    QElapsedTimer timer;
    timer.start();

    // The threshold is a level of what the microphone gave, as the live
    // tracker measures it on the recording.  Our audio model cannot say
    // what that was: Tony has every audio file read normalised to its
    // peak (the "normalise audio" preference), and a take of nothing but
    // quiet music would read as loud as any.  So the file the model was
    // opened from is read again here, as it is.  A take's file holds the
    // samples as they were recorded (TakeAudio), in a WAV file at the
    // model's rate, which a WavFileReader reads from as it is asked.  Not
    // through AudioFileReaderFactory, which decodes a file that fits in
    // memory into memory, all of it, before it gives a frame; but a file
    // at another rate is left to it, as it resamples
    auto audio = ModelById::getAs<WaveFileModel>(m_fileModel);
    std::unique_ptr<AudioFileReader> reader;
    if (audio) {
        FileSource source(audio->getLocation());
        source.waitForData();
        if (WavFileReader::supports(source)) {
            reader.reset(new WavFileReader(source));
        }
        if (!reader || !reader->isOK() ||
            reader->getSampleRate() != audio->getSampleRate()) {
            AudioFileReaderFactory::Parameters parameters;
            parameters.targetRate = audio->getSampleRate();
            parameters.normalisation =
                AudioFileReaderFactory::Normalisation::None;
            reader.reset(AudioFileReaderFactory::createReader
                         (source, parameters));
        }
    }
    if (!reader || !reader->isOK() || reader->getChannelCount() < 1) {
        // Nothing to measure: merged as it is, rather than not at all
        cerr << "Analyser::gateRangedEvents: the audio cannot be read as it "
             << "was recorded, so the voice threshold is not applied" << endl;
        return;
    }

    // Frames of the model are those of the file from its start frame on
    const sv_frame_t offset = audio->getStartFrame();
    const int channels = reader->getChannelCount();
    AudioFileReader *file = reader.get();
    VoiceGate::Reader read = [file, offset, channels]
        (sv_frame_t start, sv_frame_t count) {
        floatvec_t mixdown;
        sv_frame_t from = start - offset;
        if (from < 0) {
            sv_frame_t before = std::min(count, -from);
            mixdown.assign(size_t(before), 0.f);
            from = 0;
            count -= before;
        }
        if (count <= 0) return mixdown;
        // The channels' sum, as Model::getData(-1, ...) gives it
        const floatvec_t frames = file->getInterleavedFrames(from, count);
        const size_t got = frames.size() / size_t(channels);
        mixdown.reserve(mixdown.size() + got);
        for (size_t i = 0; i < got; ++i) {
            float sum = 0.f;
            for (int c = 0; c < channels; ++c) {
                sum += frames[i * size_t(channels) + size_t(c)];
            }
            mixdown.push_back(sum);
        }
        return mixdown;
    };

    // A block at a time, and only around the stamps there are: a long
    // take is never in memory all at once
    VoiceGate::LevelOf levelOf = VoiceGate::lookup
        (m_rangedGate.measureLevels(m_rangedGate.stampsOf(pitch, notes),
                                    channels, read));

    EventVector keptPitch = m_rangedGate.gatePitch(pitch, levelOf);
    EventVector keptNotes = m_rangedGate.gateNotes(notes, levelOf);

    // A note that is kept either is as it was or has been trimmed
    int trimmed = 0;
    for (const Event &e : keptNotes) {
        if (std::find(notes.begin(), notes.end(), e) == notes.end()) {
            ++trimmed;
        }
    }

    cerr << "Analyser::gateRangedEvents: " << (pitch.size() - keptPitch.size())
         << " of " << pitch.size() << " pitch event(s) dropped, " << trimmed
         << " of " << notes.size() << " note(s) trimmed and "
         << (notes.size() - keptNotes.size()) << " dropped, in "
         << double(timer.nsecsElapsed()) / 1.0e6 << " ms" << endl;

    pitch = keptPitch;
    notes = keptNotes;
}

void
Analyser::discardRangedAnalysis()
{
    if (m_rangedLayers.empty()) {
        m_rangedPitchModel = {};
        m_rangedNotesModel = {};
        return;
    }

    // Cleared before anything is cancelled or deleted: a completion
    // signal that arrives from a transform we are abandoning then finds
    // nothing to merge, and deleteLayer() below reaches
    // layerAboutToBeDeleted() with the layers already forgotten
    std::vector<Layer *> doomed;
    doomed.swap(m_rangedLayers);
    ModelId pitchId = m_rangedPitchModel, notesId = m_rangedNotesModel;
    m_rangedPitchModel = {};
    m_rangedNotesModel = {};

    // Before the models are released: see cancelAnalyses()
    auto mtf = ModelTransformerFactory::getInstance();
    for (ModelId id : { pitchId, notesId }) {
        if (!id.isNone()) mtf->cancel(id);
    }

    for (Layer *layer : doomed) {
        // As in removeAllLayers(): force, and no removeLayerFromView,
        // so that nothing of this is left on the undo stack
        if (m_document) m_document->deleteLayer(layer, true);
    }
}

bool
Analyser::arePitchCandidatesShown() const
{
    return m_candidatesVisible;
}

void
Analyser::showPitchCandidates(bool shown) 
{
    if (m_candidatesVisible == shown) return;

    // Directly and not by command, as with every layer of our own: see
    // layersCreated()
    foreach (Layer *layer, m_reAnalysisCandidates) {
        layer->showLayer(m_pane, shown);
    }

    m_candidatesVisible = shown;
}

void
Analyser::layersCreated(Document::LayerCreationAsyncHandle handle,
                        vector<Layer *> primary,
                        vector<Layer *> additional)
{
    {
        QMutexLocker locker(&m_asyncMutex);

        // The handle is gone once this returns: whatever happens to the
        // layers, it is no longer ours to cancel
        const bool isCurrent = (handle && handle == m_currentAsyncHandle);
        if (isCurrent) m_currentAsyncHandle = 0;

        if (!isCurrent || m_reAnalysingSelection == Selection()) {
            // We don't want these!
            for (int i = 0; i < (int)primary.size(); ++i) {
                m_document->deleteLayer(primary[i]);
            }
            for (int i = 0; i < (int)additional.size(); ++i) {
                m_document->deleteLayer(additional[i]);
            }
            return;
        }

        m_reAnalysisCandidates.clear();

        vector<Layer *> all;
        for (int i = 0; i < (int)primary.size(); ++i) {
            all.push_back(primary[i]);
        }
        for (int i = 0; i < (int)additional.size(); ++i) {
            all.push_back(additional[i]);
        }

        for (int i = 0; i < (int)all.size(); ++i) {
            TimeValueLayer *t = qobject_cast<TimeValueLayer *>(all[i]);
            if (t) adoptCandidate(t);
        }

        if (!all.empty()) {
            bool show = m_candidatesVisible;
            m_candidatesVisible = !show; // to ensure the following takes effect
            showPitchCandidates(show);
        }

        // The candidates fill in as their transforms run: they are
        // ready to choose from when all have finished. By member
        // pointer, as in connectAnalysisLayers(); emitted on the
        // transform's thread, so delivered here queued
        for (Layer *layer : m_reAnalysisCandidates) {
            auto model = ModelById::get(layer->getModel());
            if (!model) continue;
            connect(model.get(), &Model::completionChanged,
                    this, &Analyser::candidateCompletionChanged,
                    Qt::UniqueConnection);
        }
    }

    applyDisplayRatio();
    emit layersChanged();

    // They may have finished already, and then say so no more
    candidateCompletionChanged({});
}

void
Analyser::candidateCompletionChanged(ModelId)
{
    if (m_reAnalysisDone || m_reAnalysingSelection.isEmpty() ||
        isReAnalysing()) {
        return;
    }

    for (Layer *layer : m_reAnalysisCandidates) {
        auto model = ModelById::get(layer->getModel());
        if (model && !model->isReady()) return;
    }

    m_reAnalysisDone = true;
    emit pitchCandidatesReady();
}

bool
Analyser::haveHigherPitchCandidate() const
{
    if (m_reAnalysisCandidates.empty()) return false;
    return (m_currentCandidate < 0 ||
            (m_currentCandidate + 1 < (int)m_reAnalysisCandidates.size()));
}    

bool
Analyser::haveLowerPitchCandidate() const
{
    if (m_reAnalysisCandidates.empty()) return false;
    return (m_currentCandidate < 0 || m_currentCandidate >= 1);
}    

void
Analyser::switchPitchCandidate(Selection sel, bool up)
{
    int index = pitchCandidateStep(sel, up);
    if (index < 0) return;
    chooseCandidate(sel, index);
}

int
Analyser::pitchCandidateStep(Selection sel, bool up) const
{
    if (m_reAnalysisCandidates.empty()) return -1;

    std::vector<PitchCandidates::Track> candidates;
    for (const Layer *layer : m_reAnalysisCandidates) {
        candidates.push_back(trackWithin(layer, sel));
    }
    return PitchCandidates::step(candidates, trackWithin(m_layers[PitchTrack], sel), up);
}

void
Analyser::chooseCandidate(Selection sel, int index)
{
    if (index < 0 || index >= int(m_reAnalysisCandidates.size())) return;

    Layer *pitchTrack = m_layers[PitchTrack];
    if (!pitchTrack) return;

    // Only where the candidates are: they are of the selection that was
    // re-analysed, and hold nothing of another (a second selection, made
    // with Ctrl), which their pitches would otherwise be taken out of
    // and nothing put into
    sv_frame_t from = std::max(sel.getStartFrame(),
                               m_reAnalysingSelection.getStartFrame());
    sv_frame_t to = std::min(sel.getEndFrame(),
                             m_reAnalysingSelection.getEndFrame());
    if (m_reAnalysingSelection.isEmpty() || to <= from) return;
    Selection within(from, to);

    m_currentCandidate = index;

    Clipboard clip;
    m_reAnalysisCandidates[index]->copy(m_pane, within, clip);
    pitchTrack->deleteSelection(within);
    pitchTrack->paste(m_pane, clip, 0, false);

    stackLayers();
}

bool
Analyser::havePitchCandidatesFor(Selection sel) const
{
    return m_reAnalysisDone && sel == m_reAnalysingSelection;
}

void
Analyser::stackLayers()
{
    // raise the pitch track, then notes on top (if present)
    if (m_layers[PitchTrack]) {
        m_paneStack->setCurrentLayer(m_pane, m_layers[PitchTrack]);
    }
    if (m_layers[Notes] && !m_layers[Notes]->isLayerDormant(m_pane)) {
        m_paneStack->setCurrentLayer(m_pane, m_layers[Notes]);
    }
}

void
Analyser::shiftOctave(Selection sel, bool up)
{
    float factor = (up ? 2.f : 0.5f);
    
    vector<Layer *> actOn;

    Layer *pitchTrack = m_layers[PitchTrack];
    if (pitchTrack) actOn.push_back(pitchTrack);

    foreach (Layer *layer, actOn) {
        
        Clipboard clip;
        layer->copy(m_pane, sel, clip);
        layer->deleteSelection(sel);

        Clipboard shifted;
        foreach (Event e, clip.getPoints()) {
            if (e.hasValue()) {
                Event se = e.withValue(e.getValue() * factor);
                shifted.addPoint(se);
            } else {
                shifted.addPoint(e);
            }
        }
        
        layer->paste(m_pane, shifted, 0, false);
    }
}

void
Analyser::deletePitches(Selection sel)
{
    Layer *pitchTrack = m_layers[PitchTrack];
    if (!pitchTrack) return;

    pitchTrack->deleteSelection(sel);
}

void
Analyser::abandonReAnalysis(Selection sel)
{
    // A compound command is already in progress

    discardPitchCandidates();

    Layer *myLayer = m_layers[PitchTrack];
    if (!myLayer) return;
    myLayer->deleteSelection(sel);
    myLayer->paste(m_pane, m_preAnalysis, 0, false);
}    

void
Analyser::clearReAnalysis()
{
    discardPitchCandidates();
}

void
Analyser::discardPitchCandidates()
{
    // Deleted outright, with no command: see layersCreated(). They exist
    // only once their transform has finished, so there is none to cancel
    vector<Layer *> doomed = m_reAnalysisCandidates;
    m_reAnalysisCandidates.clear(); // before deleteLayer() tells us of each
    if (m_document) {
        for (Layer *layer : doomed) {
            m_document->deleteLayer(layer, true);
        }
    }

    m_currentCandidate = -1;
    m_reAnalysingSelection = Selection();
    m_reAnalysisDone = false;
    m_candidatesVisible = false;
}

void
Analyser::layerAboutToBeDeleted(Layer *doomed)
{
    // Called for every layer the document deletes, ours or not

    vector<Layer *> notDoomed;

    foreach (Layer *layer, m_reAnalysisCandidates) {
        if (layer != doomed) {
            notDoomed.push_back(layer);
        }
    }

    if (notDoomed.size() != m_reAnalysisCandidates.size()) {
        m_reAnalysisCandidates = notDoomed;
        // The index no longer means the candidate it did
        m_currentCandidate = -1;
    }

    // A layer of a run making the voice tracks, deleted by someone else:
    // that run cannot finish (voiceTracksCompletionChanged() finds it
    // gone). We clear m_voiceLayers before deleting them ourselves
    for (Layer *&layer : m_voiceLayers) {
        if (layer == doomed) layer = nullptr;
    }

    // A temporary layer of a ranged analysis, deleted by someone else --
    // we clear m_rangedLayers before deleting them ourselves
    auto r = std::find(m_rangedLayers.begin(), m_rangedLayers.end(), doomed);
    if (r != m_rangedLayers.end()) {
        m_rangedLayers.erase(r);
        if (m_rangedLayers.empty()) {
            m_rangedPitchModel = {};
            m_rangedNotesModel = {};
        }
    }

    // A layer of ours deleted by someone else, e.g. by a command
    // dropped from the undo history
    for (auto &entry : m_layers) {
        if (entry.second == doomed) entry.second = nullptr;
    }
}

void
Analyser::takePitchTrackFrom(Layer *otherLayer)
{
    Layer *myLayer = m_layers[PitchTrack];
    if (!myLayer || !otherLayer) return;

    auto myModel = ModelById::get(myLayer->getModel());
    auto otherModel = ModelById::get(otherLayer->getModel());
    if (!myModel || !otherModel) return;

    Clipboard clip;
    
    Selection sel = Selection(myModel->getStartFrame(),
                              myModel->getEndFrame());
    myLayer->deleteSelection(sel);

    sel = Selection(otherModel->getStartFrame(),
                    otherModel->getEndFrame());
    otherLayer->copy(m_pane, sel, clip);

    // Remove all pitches <= 0Hz -- we now save absent pitches as 0Hz
    // values when exporting a pitch track, so we need to exclude them
    // here when importing again
    EventVector after;
    int excl = 0;
    for (const auto &p: clip.getPoints()) {
        if (p.hasValue() && p.getValue() > 0.f) {
            after.push_back(p);
        } else {
            ++excl;
        }
    }
    clip.setPoints(after);

    myLayer->paste(m_pane, clip, 0, false);
}

void
Analyser::getEnclosingSelectionScope(sv_frame_t f, sv_frame_t &f0, sv_frame_t &f1)
{
    FlexiNoteLayer *flexiNoteLayer = 
        qobject_cast<FlexiNoteLayer *>(m_layers[Notes]);

    sv_frame_t f0i = f, f1i = f;
    int res = 1;

    if (!flexiNoteLayer) {
        f0 = f1 = f;
        return;
    }
    
    flexiNoteLayer->snapToFeatureFrame(m_pane, f0i, res, Layer::SnapLeft, -1);
    flexiNoteLayer->snapToFeatureFrame(m_pane, f1i, res, Layer::SnapRight, -1);

    f0 = (f0i < 0 ? 0 : f0i);
    f1 = (f1i < 0 ? 0 : f1i);
}

QString
Analyser::getSettingsGroup() const
{
    // The colour scheme is what tells the singing track's analyser from
    // the reference's (only MainWindow::setupSingingTrackAnalyser() makes
    // one with the secondary colours).  Each keeps its toggles apart, so
    // that neither changes what the other shows or plays
    return m_colorScheme == SecondaryColors ?
        PlaybackSettings::kSingingGroup : PlaybackSettings::kReferenceGroup;
}

void
Analyser::loadState(Component c)
{
    // Everything read before anything is applied, and nothing written
    // back: the settings are what the user chose, and a load is not a
    // choice.  The spectrogram plays through the play parameters of the
    // reference's model, which are the audio's: only whether it is on
    // show is its own, and its audible setting, which once came back in
    // place of the audio's, is neither read nor written
    //
    // A level and a pan not in the settings are what the layer has now:
    // the fixed ones addWaveform() and configureAnalysisLayers() give a
    // new layer, or a session's for the layers it had.  What the command
    // line keeps off is kept off, over the settings
    QSettings settings;
    const QString group = getSettingsGroup();
    const bool playable = (c != Spectrogram);
    const bool levelled = keepsLevel(c);
    bool v = !m_keptHidden.count(c) &&
        PlaybackSettings::visible(settings, group, c, c != Spectrogram);
    bool a = playable && !m_keptSilent.count(c) &&
        PlaybackSettings::audible(settings, group, c, true);
    float gain = 1.f, pan = 0.f;
    if (levelled) {
        gain = float(PlaybackSettings::gain(settings, group, c, getGain(c)));
        pan = float(PlaybackSettings::pan(settings, group, c, getPan(c)));
    }
    applyVisible(c, v);
    if (playable) applyAudible(c, a);
    if (levelled) {
        applyGain(c, gain);
        applyPan(c, pan);
    }
}

bool
Analyser::keepsLevel(Component c) const
{
    // The toolbar has level controls for the reference's audio, pitch
    // and notes only.  The spectrogram plays through the audio's play
    // parameters
    return m_colorScheme != SecondaryColors && c != Spectrogram;
}

void
Analyser::keepHidden(Component c)
{
    m_keptHidden.insert(c);
    applyVisible(c, false);
}

void
Analyser::keepSilent(Component c)
{
    m_keptSilent.insert(c);
    applyAudible(c, false);
}

void
Analyser::setIntelligentActions(bool on) 
{
    std::cerr << "toggle setIntelligentActions " << on << std::endl;

    FlexiNoteLayer *flexiNoteLayer = 
        qobject_cast<FlexiNoteLayer *>(m_layers[Notes]);
    if (flexiNoteLayer) {
        flexiNoteLayer->setIntelligentActions(on);
    }
}

bool
Analyser::isVisible(Component c) const
{
    if (m_layers[c]) {
        return !m_layers[c]->isLayerDormant(m_pane);
    } else {
        return false;
    }
}

void
Analyser::setVisible(Component c, bool v)
{
    if (!applyVisible(c, v)) return;
    QSettings settings;
    PlaybackSettings::setVisible(settings, getSettingsGroup(), c, v);
}

bool
Analyser::applyVisible(Component c, bool v)
{
    if (!m_layers[c]) return false;

    m_layers[c]->setLayerDormant(m_pane, !v);

    if (v) {
        if (c == Notes) {
            m_paneStack->setCurrentLayer(m_pane, m_layers[c]);
        } else if (c == PitchTrack) {
            // raise the pitch track, then notes on top (if present)
            m_paneStack->setCurrentLayer(m_pane, m_layers[c]);
            if (m_layers[Notes] &&
                !m_layers[Notes]->isLayerDormant(m_pane)) {
                m_paneStack->setCurrentLayer(m_pane, m_layers[Notes]);
            }
        }
    }

    m_pane->layerParametersChanged();
    return true;
}

bool
Analyser::isAudible(Component c) const
{
    if (m_layers[c]) {
        auto params = m_layers[c]->getPlayParameters();
        if (!params) return false;
        return params->isPlayAudible();
    } else {
        return false;
    }
}

void
Analyser::setAudible(Component c, bool a)
{
    if (!applyAudible(c, a)) return;
    // The spectrogram's play parameters are the audio's (see loadState())
    if (c == Spectrogram) return;
    QSettings settings;
    PlaybackSettings::setAudible(settings, getSettingsGroup(), c, a);
}

bool
Analyser::applyAudible(Component c, bool a)
{
    if (!m_layers[c]) return false;
    auto params = m_layers[c]->getPlayParameters();
    if (!params) return false;
    params->setPlayAudible(a);
    return true;
}

float
Analyser::getGain(Component c) const
{
    if (m_layers[c]) {
        auto params = m_layers[c]->getPlayParameters();
        if (!params) return 1.f;
        return params->getPlayGain();
    } else {
        return 1.f;
    }
}
    
void
Analyser::setGain(Component c, float gain)
{
    if (!applyGain(c, gain) || !keepsLevel(c)) return;
    QSettings settings;
    PlaybackSettings::setGain(settings, getSettingsGroup(), c, gain);
}

bool
Analyser::applyGain(Component c, float gain)
{
    if (!m_layers[c]) return false;
    auto params = m_layers[c]->getPlayParameters();
    if (!params) return false;
    params->setPlayGain(gain);
    return true;
}

float
Analyser::getPan(Component c) const
{
    if (m_layers[c]) {
        auto params = m_layers[c]->getPlayParameters();
        if (!params) return 1.f;
        return params->getPlayPan();
    } else {
        return 1.f;
    }
}
    
void
Analyser::setPan(Component c, float pan)
{
    if (!applyPan(c, pan) || !keepsLevel(c)) return;
    QSettings settings;
    PlaybackSettings::setPan(settings, getSettingsGroup(), c, pan);
}

bool
Analyser::applyPan(Component c, float pan)
{
    if (!m_layers[c]) return false;
    auto params = m_layers[c]->getPlayParameters();
    if (!params) return false;
    params->setPlayPan(pan);
    return true;
}


    
