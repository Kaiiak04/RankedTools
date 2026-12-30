using System;
using System.Globalization;
using System.Text;
using BeatSaberMarkupLanguage.Attributes;
using Newtonsoft.Json.Linq;
using RankedTools.Pcvr.Core;
using UnityEngine;
using UnityEngine.UI;

namespace RankedTools.Pcvr.UI;

internal sealed class RecommendationsHost : ObservableHost, IDisposable
{
    private readonly Session session;
    private int listIndex,songIndex,serviceIndex;
    private bool showAbility,disposed;
    private Texture2D? texture;
    private string chartError="";
    internal Action? Close { get; set; }
    [UIComponent("ability-image")] private RawImage image = null!;
    public RecommendationsHost(Session session) { this.session=session; session.Changed+=Changed; }
    private JArray Lists => session.Snapshot["playlists"] as JArray??new JArray();
    private JObject? List => Lists.Count==0?null:Lists[Math.Min(listIndex,Lists.Count-1)] as JObject;
    private JArray Entries => List?["entries"] as JArray??new JArray();
    private JObject? Song => Entries.Count==0?null:Entries[Math.Min(songIndex,Entries.Count-1)] as JObject;
    [UIValue("status")] public string Status => RefreshStatusText.Summary(session.Snapshot.Value<string>("status")??"");
    [UIValue("refresh-notes")] public string RefreshNotes => session.Snapshot.Value<string>("status")??"";
    [UIValue("has-refresh-notes")] public bool HasRefreshNotes => RefreshNotes.Length>0;
    [UIValue("can-refresh")] public bool CanRefresh => !session.Busy;
    [UIValue("show-details")] public bool ShowDetails => !showAbility;
    [UIValue("show-ability")] public bool ShowAbility => showAbility;
    [UIValue("has-chart")] public bool HasChart => showAbility && texture!=null;
    [UIValue("details")] public string Details => showAbility?AbilityDetails():SongDetails();
    [UIValue("chart-notes")] public string ChartNotes => "Gray dots show raw PP or AP from your best scores. Older scores are dimmer. The cyan trend informs personal recommendations. Gold marks its high point. Shading marks the area outside your played range.";
    public void Open() { Changed(); if(!session.Busy)Refresh(); }
    [UIAction("back")] private void Back() => Close?.Invoke();
    [UIAction("refresh")] private async void Refresh() { try { await session.Refresh(); } catch(Exception e) { if(!disposed)session.Report(e.Message); } }
    [UIAction("details-view")] private void DetailsView() { showAbility=false; Notify(); }
    [UIAction("ability-view")] private void AbilityView() { showAbility=true; UploadChart(); Notify(); }
    [UIAction("previous-list")] private void PreviousList() => ChangeList(-1);
    [UIAction("next-list")] private void NextList() => ChangeList(1);
    [UIAction("previous-song")] private void PreviousSong() => ChangeSong(-1);
    [UIAction("next-song")] private void NextSong() => ChangeSong(1);
    [UIAction("previous-service")] private void PreviousService() => ChangeService(-1);
    [UIAction("next-service")] private void NextService() => ChangeService(1);
    private void ChangeList(int direction) { if(Lists.Count==0)return; listIndex=(listIndex+direction+Lists.Count)%Lists.Count; songIndex=0; Notify(); }
    private void ChangeSong(int direction) { if(Entries.Count==0)return; songIndex=(songIndex+direction+Entries.Count)%Entries.Count; Notify(); }
    private int AbilityCount => 2+PluginConfig.AccSaberCategories.Length-1;
    private bool AbilityEnabled(int slot)
    {
        if(slot<2)return session.Snapshot.Value<bool?>(slot==0?"enableBeatLeader":"enableScoreSaber") ?? (slot==0?session.Config.EnableBeatLeader:session.Config.EnableScoreSaber);
        var enabled=session.Snapshot.Value<bool?>("enableAccSaber")??session.Config.EnableAccSaber;
        var category=session.Snapshot.Value<string>("accSaberCategory")??PluginConfig.NormalizeAccSaberCategory(session.Config.AccSaberCategory);
        return enabled && (category=="overall" || category==PluginConfig.AccSaberCategories[slot-1]);
    }
    private void ChangeService(int direction)
    {
        for(var i=0;i<AbilityCount;i++) { serviceIndex=(serviceIndex+direction+AbilityCount)%AbilityCount; if(AbilityEnabled(serviceIndex))break; }
        UploadChart(); Notify();
    }
    private void Changed()
    {
        if(disposed || session.Stopping)return;
        if(!AbilityEnabled(serviceIndex))for(var i=0;i<AbilityCount;i++)if(AbilityEnabled(i)){serviceIndex=i;break;}
        if(showAbility && !session.Busy)UploadChart();
        Notify();
    }
    private string AbilityDetails()
    {
        if(chartError.Length>0)return "Could not display points chart: "+chartError;
        var service=serviceIndex<2?PluginConfig.Scoreboards[serviceIndex]:"AccSaber - "+PluginConfig.AccSaberCategoryLabels[serviceIndex-1];
        var heading=service+" points history\n";
        var enabled=AbilityEnabled(serviceIndex);
        if(!enabled)return heading+"Enable this leaderboard's playlists, then refresh.";
        var views=session.Snapshot["abilities"] as JArray;
        var a=views!=null && serviceIndex<views.Count?views[serviceIndex]:null;
        if(a?.Value<bool?>("ready")!=true)return heading+"Refresh recommendations to load profile scores.";
        if(!string.IsNullOrEmpty(a.Value<string>("error")))return heading+a.Value<string>("error");
        if((a.Value<int?>("scoreCount")??0)==0)return heading+"No eligible ranked "+
            (serviceIndex==0?"Standard or OneSaber":"Standard")+" scores to plot yet. No Fail and sub-55% scores are excluded.";
        return heading+a.Value<int>("scoreCount")+" eligible best scores. Played range: "+F(a.Value<double>("minStars"),2)+" to "+F(a.Value<double>("maxStars"),2)+(serviceIndex>=2?" complexity.":" stars.");
    }
    private static string F(double value,int decimals=1) => value.ToString("F"+decimals,CultureInfo.InvariantCulture);
    private string SongDetails()
    {
        var list=List; if(list==null)return "Enable a leaderboard, clan or Sync playlist in Mod Settings, then refresh.";
        var service=list.Value<string>("service");
        var acc=service=="AccSaber"; var unit=acc?"AP":"PP";
        var native=service=="ScoreSaber" &&
            (session.Snapshot.Value<bool?>("scoreSaberNativePrediction") ?? session.Config.UsesScoreSaberNative);
        var text=new StringBuilder(); text.AppendLine(list.Value<string>("title")); text.AppendLine(list.Value<string>("note"));
        if(native)text.AppendLine("Source: ScoreSaber Native");
        var error=list.Value<string>("error"); if(!string.IsNullOrEmpty(error))return text+"Previous playlist preserved. "+error;
        if(list.Value<bool?>("ready")!=true)return text+"Waiting for recommendations...";
        var song=Song; if(song==null)return text+(native?"No available ScoreSaber suggestions for this playlist.":"No eligible songs found for this playlist.");
        var difficulty=song["difficulties"]?.First;
        text.AppendLine("Song "+(Math.Min(songIndex,Entries.Count-1)+1)+" of "+Entries.Count);
        text.AppendLine(song.Value<string>("songName"));
        if(list.Value<int>("kind")==3)
        {
            text.AppendLine("Ranked on at least "+(session.Snapshot.Value<int?>("requiredSyncScoreboards")??PluginConfig.NormalizeRequiredSyncScoreboards(session.Config.RequiredSyncScoreboards))+" selected scoreboards. All matching charts; no song limit.");
            foreach(var target in (song["syncTargets"] as JArray) ?? new JArray())
                text.AppendLine(target.Value<string>("characteristic")+" / "+target.Value<string>("difficulty")+": missing on "+target.Value<string>("missingService"));
            return text.ToString();
        }
        var modifier=song.Value<string>("recommendedModifier");
        var hasModifier=!string.IsNullOrEmpty(modifier);
        var stars=song.Value<double?>("effectiveStars")??difficulty?.Value<double?>("stars")??0;
        var mode=difficulty?.Value<string>("characteristic")=="OneSaber"?"OneSaber / ":"";
        text.AppendLine(mode+(difficulty?.Value<string>("name")??"")+" | "+F(stars,2)+(acc?" complexity":hasModifier?" effective stars":" stars"));
        if(hasModifier)text.AppendLine("Recommended modifier: "+modifier);
        if(acc) { var category=song.Value<string>("categoryCode")??"overall"; var index=Array.IndexOf(PluginConfig.AccSaberCategories,category); text.AppendLine("Category: "+PluginConfig.AccSaberCategoryLabels[Math.Max(0,index)]); }
        text.AppendLine("Predicted accuracy: "+F(song.Value<double>("predictedAccuracy")*100)+"%");
        text.AppendLine("Predicted score: "+F(song.Value<double>("predictedPp"))+" "+unit);
        if(native)
        {
            if(song.Value<bool>("isImprovement"))text.AppendLine("Current score: "+F(song.Value<double>("currentPp"))+" PP");
            text.Append("Estimated profile PP gain: +"+F(song.Value<double>("weightedPpGain"),2));
            return text.ToString();
        }
        var minClearRate=session.Snapshot.Value<int?>("minClearRate")??PluginConfig.NormalizeClearRate(session.Config.MinClearRate);
        if(list.Value<bool?>("clan")==true || list.Value<int>("kind")!=1)
            text.AppendLine("Min Clear Rate: "+minClearRate+"%");
        var improvement=song.Value<bool>("isImprovement"); var clan=song["clanImpact"];
        if(list.Value<bool?>("clan")==true)
        {
            text.AppendLine(improvement?"Improve an existing score":"New contribution");
            text.AppendLine("Current personal score: "+F(song.Value<double>("currentPp"))+" "+unit);
            text.AppendLine("Rough clear chance: "+F(song.Value<double>("clearChance")*100,0)+"%");
            if(clan!=null)
            {
                text.AppendLine("Remaining clan gap: "+F(clan.Value<double>("gap"),2)+" weighted PP");
                text.AppendLine("Projected clan gain: +"+F(clan.Value<double>("gain"),2)+" weighted PP");
                text.AppendLine(clan.Value<bool>("captures")?"Capture at predicted score":"Useful progress toward capture");
                if(clan["requiredPp"]!=null && clan["requiredAccuracy"]!=null)
                    text.AppendLine("Capture target: "+F(Math.Ceiling(clan.Value<double>("requiredPp")*100)/100,2)+" personal PP / "+F(Math.Ceiling(clan.Value<double>("requiredAccuracy")*10000)/100,2)+"% accuracy"+(hasModifier?" with the recommended modifier":" (unmodified)"));
                else text.AppendLine(hasModifier?"Capture exceeds the maximum with the recommended modifier.":"Capture exceeds the theoretical unmodified maximum.");
                text.AppendLine("Capture is an estimate, not a calibrated probability.");
            }
            else
            {
                text.AppendLine("Current clan gap: "+F(Math.Max(0,-song.Value<double>("priority")),2)+" weighted PP");
                text.AppendLine("Sorted by the current clan gap; personal PP filters completed targets.");
            }
        }
        else
        {
            if(improvement)text.AppendLine("Current score: "+F(song.Value<double>("currentPp"))+" "+unit);
            if(!improvement || hasModifier)text.AppendLine("Rough clear chance: "+F(song.Value<double>("clearChance")*100,0)+"%");
            text.AppendLine("Weighted "+unit+" gain if "+(improvement?"improved":"cleared")+": +"+F(song.Value<double>("weightedPpGain"),2));
            if(list.Value<int>("kind")==0 && minClearRate>0)
                text.AppendLine("Chance-adjusted gain: +"+F(song.Value<double>("weightedPpGain")*song.Value<double>("clearChance"),2));
            if(list.Value<int>("kind")==2)text.AppendLine("Sorted by weighted "+unit+" gain");
        }
        var confidence=song.Value<double>("confidence");
        text.AppendLine("Confidence: "+(confidence>=.7?"High":confidence>=.5?"Medium":"Low"));
        text.Append("Nearby history: "+song.Value<int>("nearbyClears")+" clears, "+song.Value<int>("nearbyFailures")+" failures, "+song.Value<int>("nearbyNoFail")+" NF runs");
        return text.ToString();
    }
    private void UploadChart()
    {
        ReleaseChart();
        chartError="";
        if(disposed || !showAbility || session.Busy)return;
        try
        {
            if(image==null)throw new InvalidOperationException("The ability-chart image view is unavailable.");
            var pixels=session.Engine.Chart(serviceIndex,out var width,out var height); if(pixels==null)return;
            texture=new Texture2D(width,height,TextureFormat.RGBA32,false);
            texture.wrapMode=TextureWrapMode.Clamp;
            texture.LoadRawTextureData(pixels); texture.Apply(false,true);
            // The engine already supplies a complete rectangular RGBA image.
            // Display it directly, without HMUI's sprite geometry/UV handling.
            image.texture=texture;
            image.raycastTarget=false;
        }
        catch(Exception e) { ReleaseChart(); chartError=e.Message; session.Warn("Could not display points chart: "+e.Message); }
    }
    private void ReleaseChart()
    {
        if(image!=null)image.texture=null;
        if(texture!=null)UnityEngine.Object.Destroy(texture);
        texture=null;
    }
    public void Dispose() { disposed=true; session.Changed-=Changed; ReleaseChart(); }
}
