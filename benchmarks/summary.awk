$1=="task" {
    id=$2
    if (!(id in lastCPU)) {
        if (NR!=FNR) print "new counter",id,$3
        # The optional sixth field is the thread start time since boot.
        if (NR!=FNR && $6>start) {cpu[$3]+=$4; slices[$3]+=$5}
    } else if ($4>=lastCPU[id] && $5>=lastTicks[id]) {
        cpu[$3]+=$4-lastCPU[id]
        slices[$3]+=$5-lastTicks[id]
    } else print "counter reset",id,$3
    lastCPU[id]=$4
    lastTicks[id]=$5
    task[id]=$3
    if (FILENAME==ARGV[ARGC-1]) final[id]=1
    next
}
NR==FNR {
    if ($1=="time") start=$2
    if ($1=="idle") {a[$2]=$4;b[$2]=$5;key[$2]=$3}
    if ($1=="battery") {mode=$2; level=$3; energy=$4; power=$5}
    next
}
$1=="time" {t=$2-start; printf "seconds %.2f\n", t}
$1=="battery" {
    printf "BAT0 %s %d%% %.3f W -> %s %d%% %.3f W\n",mode,level,power/1e6,$2,$3,$5/1e6
    if(mode=="Discharging" && $2==mode && energy>$4)
        printf "whole system net discharge %.3f W\n",(energy-$4)*0.0036/t
    else print "net discharge unavailable"
}
$1=="idle" && ($2 in a) && $4>=a[$2] && $5>=b[$2] {
    count[$3]+=$4-a[$2]; dt[$3]+=$5-b[$2]; total+=$4-a[$2]; seen[$2]=1
}
END {
    if (t<=0) exit 1
    for (i in task) if (!(i in final)) print "lost counter",i,task[i]
    for (name in cpu) printf "%s cpu_ms=%.3f one_core_pct=%.5f scheduled=%d\n",name,cpu[name]/1e6,cpu[name]/1e7/t,slices[name]
    for (name in count) printf "%s idle_entries=%d logical_cpu_seconds=%.2f\n",name,count[name],dt[name]/1e6
    if (length(count)) printf "system idle entries/s %.1f\n", total/t
    for (i in key) if (!(i in seen)) print "lost counter", i, key[i]
}
