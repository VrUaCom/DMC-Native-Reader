// One of a file's sounds (a VAG's chunks): the core decodes it to 16-bit mono
// PCM (dmc_sound_pcm); the shell only plays the samples, as Android does.
@preconcurrency import AVFoundation
import CDMCReader

@MainActor
final class SoundPlayer {
    private let engine = AVAudioEngine()
    private let player = AVAudioPlayerNode()
    private var format: AVAudioFormat?
    private var turn = 0
    /// Called on the main queue when a sound has played to its end.
    var ended: (() -> Void)?

    /// Plays `samples` at `rate` Hz from the start, stopping what played before.
    func play(samples: [Int16], rate: UInt32) {
        stop()
        guard !samples.isEmpty, rate > 0,
              let format = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: Double(rate),
                                         channels: 1, interleaved: false),
              let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: AVAudioFrameCount(samples.count)),
              let out = buffer.floatChannelData?[0] else { return }
        for (index, sample) in samples.enumerated() { out[index] = Float(sample) / 32768.0 }
        buffer.frameLength = AVAudioFrameCount(samples.count)
        if self.format != format {
            engine.disconnectNodeOutput(player)
            if player.engine == nil { engine.attach(player) }
            engine.connect(player, to: engine.mainMixerNode, format: format)
            self.format = format
        }
        do {
            if !engine.isRunning { try engine.start() }
        } catch {
            return
        }
        turn += 1
        let mine = turn
        player.scheduleBuffer(buffer, at: nil, options: [], completionCallbackType: .dataPlayedBack) { [weak self] _ in
            DispatchQueue.main.async {
                guard let self, self.turn == mine else { return }
                self.ended?()
            }
        }
        player.play()
    }

    func stop() {
        turn += 1
        if player.engine != nil { player.stop() }
    }
}

/// A recorded film's sound, mixed by the core (spider/film_sound.h).
@MainActor
final class FilmSound {
    private let handle = dmc_film_sound_new()
    deinit { dmc_film_sound_free(handle) }

    func play(_ samples: [Int16], rate: UInt32) { dmc_film_sound_play(handle, samples, samples.count, rate) }
    func stop() { dmc_film_sound_stop(handle) }

    /// The film's next `frames` sample frames, interleaved.
    func read(_ session: ReaderSession, frame: Float, playing: Bool, frames: Int) -> [Int16] {
        var out = [Int16](repeating: 0, count: frames * Int(DMC_FILM_SOUND_CHANNELS))
        dmc_film_sound_read(handle, session.handle, frame, playing, frames, &out)
        return out
    }
}
