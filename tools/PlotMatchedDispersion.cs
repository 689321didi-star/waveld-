// Compile with the installed .NET Framework csc and System.Windows.Forms.DataVisualization.
// This creates an image without displaying a window or changing execution policy.
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Globalization;
using System.IO;
using System.Windows.Forms.DataVisualization.Charting;

class PlotMatchedDispersion {
    static readonly CultureInfo Culture=CultureInfo.InvariantCulture;
    static List<Dictionary<string,string>> Csv(string path){
        var result=new List<Dictionary<string,string>>();
        using(var input=new StreamReader(path)){
            string[] header=input.ReadLine().Split(',');string line;
            while((line=input.ReadLine())!=null){var fields=line.Split(',');var row=new Dictionary<string,string>();
                if(fields.Length!=header.Length)throw new InvalidDataException("CSV column mismatch");
                for(int i=0;i<header.Length;i++)row.Add(header[i],fields[i]);result.Add(row);}
        }return result;
    }
    static double Number(Dictionary<string,string> row,string key){return double.Parse(row[key],Culture);}
    static ChartArea Area(Chart chart,string name,float top,float height,string yTitle,double xmin,double xmax,double interval){
        var area=new ChartArea(name);chart.ChartAreas.Add(area);area.Position=new ElementPosition(0,top,100,height);
        area.AxisX.Minimum=xmin;area.AxisX.Maximum=xmax;area.AxisX.Interval=interval;
        area.AxisX.Title=name=="trace"?"Time (s)":"Frequency (Hz)";area.AxisY.Title=yTitle;
        foreach(var axis in new[]{area.AxisX,area.AxisY}){
            axis.MajorGrid.LineColor=Color.FromArgb(225,230,235);axis.LineColor=Color.FromArgb(90,100,110);
            axis.TitleFont=new Font("Segoe UI",12);axis.LabelStyle.Font=new Font("Segoe UI",11);axis.IsStartedFromZero=false;
        }
        area.AxisX.LabelStyle.Format=name=="trace"?"0.00":"0";area.AxisY.LabelStyle.Format=name=="P"?"0.000":"0.00";return area;
    }
    static Series Line(Chart chart,string name,string area,Color color){
        var series=new Series(name);series.ChartArea=area;series.ChartType=SeriesChartType.Line;
        series.BorderWidth=3;series.Color=color;series.IsVisibleInLegend=false;chart.Series.Add(series);return series;
    }
    static int Main(string[] args){
        try{
            if(args.Length!=3)throw new ArgumentException("Usage: PlotMatchedDispersion dispersion.csv trace_overlay.csv new-output.png");
            if(File.Exists(args[2]))throw new IOException("Refusing to overwrite an existing plot");
            var rows=Csv(args[0]);var traces=Csv(args[1]);
            using(var chart=new Chart()){
                chart.Width=1600;chart.Height=1200;chart.BackColor=Color.White;chart.Font=new Font("Segoe UI",12);
                chart.AntiAliasing=AntiAliasingStyles.All;chart.TextAntiAliasingQuality=TextAntiAliasingQuality.High;
                var title=chart.Titles.Add("Matched production CUDA kernels | h = 10 m, dt = 0.25 ms, Ricker 20 Hz");
                title.Font=new Font("Segoe UI",16,FontStyle.Bold);
                var legend=new Legend("programs");legend.Docking=Docking.Top;legend.Alignment=StringAlignment.Center;
                legend.Font=new Font("Segoe UI",12);chart.Legends.Add(legend);
                var p=Area(chart,"P",9,27,"P phase-speed error (%)",10,50,10);p.AxisY.Minimum=-.01;p.AxisY.Maximum=.04;p.AxisY.Interval=.01;
                var s=Area(chart,"S",39,27,"S phase-speed error (%)",10,50,10);s.AxisY.Minimum=-2.5;s.AxisY.Maximum=.5;s.AxisY.Interval=.5;
                var pulseArea=Area(chart,"trace",71,26,"Vy (m/s)",.43,.70,.05);
                pulseArea.AxisX.Title="Time (s) | S-wave, receiver X = 3160 m";
                foreach(var program in new[]{"wave3d","v2"}){
                    var color=program=="wave3d"?Color.FromArgb(30,105,185):Color.FromArgb(220,100,40);
                    foreach(var mode in new[]{"P","S"}){
                        var series=Line(chart,program+"_"+mode,mode,color);series.IsVisibleInLegend=mode=="P";
                        series.LegendText=program=="wave3d"?"Wave3D (12th order)":"SeisSim V2 (8th order)";
                        foreach(var row in rows){if(row["program"]!=program||row["mode"]!=mode)continue;
                            double frequency=Number(row,"frequency_hz");if(frequency>50.000001)continue;
                            int at=series.Points.AddXY(frequency,Number(row,"phase_error_percent"));
                            if(Math.Abs(frequency-20)<1e-5||Math.Abs(frequency-40)<1e-5||Math.Abs(frequency-50)<1e-5){series.Points[at].MarkerStyle=MarkerStyle.Circle;series.Points[at].MarkerSize=8;}
                        }
                    }
                    var pulse=Line(chart,program+"_pulse","trace",color);
                    foreach(var row in traces){double time=Number(row,"time_s");if(time<.43||time>.70)continue;
                        pulse.Points.AddXY(time,Number(row,program+"_s_r2"));}
                }
                chart.SaveImage(Path.GetFullPath(args[2]),ChartImageFormat.Png);
            }
            Console.WriteLine("Matched phase and unprocessed pulse figure saved: "+args[2]);return 0;
        }catch(Exception error){Console.Error.WriteLine(error.Message);return 1;}
    }
}
