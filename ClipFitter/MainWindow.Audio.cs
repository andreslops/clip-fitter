using System.Windows;
using System.Windows.Controls;
using ClipFitter.Media;
using ClipFitter.Ui;

namespace ClipFitter;

// The AUDIO panel: keep or remove tracks, their volumes, master volume and mixing.
public partial class MainWindow
{
    const int VisibleTracks = 3;        // more than this scrolls

    /// <summary>The audio settings for the copy.</summary>
    public AudioMix Audio { get; private set; } = new(0);

    readonly List<(CheckBox Keep, AsciiSlider Volume)> trackRows = [];

    /// <summary>Raised when the master volume changes here, so the player can follow.</summary>
    public event Action? MasterChanged;

    void BuildAudio()
    {
        MixToggle.Click += (_, _) =>
        {
            Audio.Mix = MixToggle.IsChecked == true;
            UpdateAudioSummary();
            UpdateEstimate();
        };
        MasterSlider.Changed += value =>
        {
            Audio.Master = value;
            MasterChanged?.Invoke();
        };
        ShowTracks();
    }

    /// <summary>Sets the master volume from the player, keeping this slider in step.</summary>
    public void SetMaster(double value)
    {
        Audio.Master = value;
        MasterSlider.Percent = (int)Math.Round(value * 100);
    }

    /// <summary>Rebuilds the track rows for the open video.</summary>
    void ShowTracks()
    {
        TrackList.Children.Clear();
        trackRows.Clear();
        var tracks = Video?.Audio ?? [];
        Audio = new AudioMix(tracks.Count);

        for (var i = 0; i < tracks.Count; i++)
        {
            var track = i;
            var keep = new CheckBox
            {
                Content = tracks[i].Describe(i + 1), IsChecked = true,
                Style = (Style)FindResource("AsciiToggle"), VerticalAlignment = VerticalAlignment.Center,
            };
            var volume = new AsciiSlider { VerticalAlignment = VerticalAlignment.Center };
            keep.Click += (_, _) => SetKeep(track, keep.IsChecked == true);
            volume.Changed += value => Audio.Volume[track] = value;

            var row = new DockPanel { Margin = new Thickness(0, 1, 4, 1) };
            DockPanel.SetDock(volume, Dock.Right);
            row.Children.Add(volume);
            row.Children.Add(keep);
            TrackList.Children.Add(row);
            trackRows.Add((keep, volume));
        }
        if (tracks.Count == 0)
        {
            TrackList.Children.Add(new TextBlock
            {
                Text = Video != null ? "no audio tracks" : "no video loaded", Style = (Style)FindResource("LabelText"),
            });
        }

        MixToggle.IsChecked = Audio.Mix;
        MasterSlider.Percent = 100;
        // Show up to three rows; the rest scroll.
        TrackList.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        var rowHeight = TrackList.DesiredSize.Height / Math.Max(1, TrackList.Children.Count);
        TrackScroll.MaxHeight = Math.Ceiling(rowHeight * VisibleTracks);
        TrackScroll.ScrollToTop();
        UpdateAudioSummary();
    }

    public void SetKeep(int track, bool keep)
    {
        Audio.Keep[track] = keep;
        trackRows[track].Keep.IsChecked = keep;
        trackRows[track].Volume.IsEnabled = keep && encoding == null && !loading;
        UpdateAudioSummary();
        UpdateEstimate();
    }

    public void SetVolume(int track, double volume)
    {
        Audio.Volume[track] = volume;
        trackRows[track].Volume.Percent = (int)Math.Round(volume * 100);
    }

    public void SetMix(bool mix)
    {
        Audio.Mix = mix;
        MixToggle.IsChecked = mix;
        UpdateAudioSummary();
        UpdateEstimate();
    }

    void SetAudioReady(bool ready)
    {
        var hasAudio = ready && Audio.TrackCount > 0;
        MixToggle.IsEnabled = hasAudio;
        MasterSlider.IsEnabled = hasAudio;
        for (var i = 0; i < trackRows.Count; i++)
        {
            trackRows[i].Keep.IsEnabled = ready;
            trackRows[i].Volume.IsEnabled = ready && Audio.Keep[i];
        }
    }

    void UpdateAudioSummary()
    {
        var count = Audio.OutputTracks();
        if (Audio.TrackCount == 0)
            AudioSummary.Text = "";
        else if (count == 0)
            AudioSummary.Text = "-> the copy will be silent";
        else
            AudioSummary.Text = $"-> {count} audio track{(count > 1 ? "s" : "")} in the copy";
        AudioSummary.Foreground = Audio.TrackCount > 0 && count == 0 ? Palette.Warn : Palette.Label;
    }
}
