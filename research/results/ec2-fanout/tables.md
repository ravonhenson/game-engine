# EC2 fanout and bandwidth trials

The [study](../../FANOUT.md) explains each configuration. The tables include failed trials and mark incomplete measurements with a dash. Rates include setup and drain.


### smoke

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 8 | 1 | 1/1 | 0.983 / 1.490 / 1.576 / 1.576 | 0 | 0 | 31.978 | 0.2 |
| 8 | 2 | 1/1 | 0.939 / 1.432 / 1.507 / 1.507 | 0 | 0 | 31.906 | 0.2 |

### priority

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1296 | 6 | 3/3 | 13.405 / 16.715 / 21.094 / 22.343, 13.509 / 15.842 / 16.786 / 19.638, 13.597 / 15.957 / 17.642 / 18.902 | 0, 0, 0 | 0, 0, 0 | 30.857, 31.324, 31.204 | 3255.7, 3279.4, 3278.8 |
| 1440 | 6 | 2/3 | 15.793 / 20.915 / 22.624 / 24.131, 15.846 / 21.768 / 24.026 / 26.338, 15.574 / 21.096 / 25.024 / 27.588 | 0, 0, 0 | 0, 0, 0 | 31.092, 27.84, 31.045 | 4019.2, 4018.4, 4019.0 |

### early

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1296 | 6 | 3/3 | 13.677 / 16.016 / 17.865 / 19.479, 13.558 / 16.146 / 17.852 / 18.684, 13.550 / 15.606 / 16.569 / 17.634 | 0, 0, 0 | 0, 0, 0 | 31.062, 31.27, 31.218 | 3281.1, 3298.9, 3296.3 |
| 1440 | 6 | 2/3 | 16.174 / 22.034 / 24.276 / 26.239, 16.153 / 22.468 / 26.381 / 27.494, 16.019 / 21.436 / 24.419 / 25.328 | 0, 0, 0 | 0, 0, 0 | 28.726, 31.085, 31.163 | 4041.9, 4041.6, 4041.9 |

### parallel

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1296 | 6 | 3/3 | 8.921 / 10.808 / 11.286 / 11.935, 8.959 / 10.813 / 11.405 / 13.641, 8.864 / 10.661 / 11.282 / 12.041 | 0, 0, 0 | 0, 0, 0 | 27.971, 30.859, 30.989 | 3292.1, 3298.0, 3295.8 |
| 1440 | 6 | 3/3 | 10.189 / 12.444 / 12.972 / 13.721, 10.182 / 12.420 / 13.177 / 13.884, 10.192 / 12.464 / 13.139 / 13.906 | 0, 0, 0 | 0, 0, 0 | 30.832, 30.696, 28.294 | 4039.6, 4040.1, 4040.3 |

### delta

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1296 | 6 | 3/3 | 8.499 / 12.546 / 14.911 / 16.851, 8.538 / 12.887 / 14.418 / 15.987, 8.536 / 12.688 / 14.667 / 16.117 | 0, 0, 0 | 0, 0, 0 | 28.172, 28.146, 31.21 | 1835.8, 1838.8, 1837.9 |
| 1440 | 6 | 3/3 | 10.096 / 14.763 / 16.386 / 19.335, 10.077 / 14.794 / 17.090 / 19.123, 10.085 / 15.130 / 18.081 / 20.109 | 0, 0, 0 | 0, 0, 0 | 30.942, 27.796, 29.123 | 2251.9, 2252.0, 2251.9 |

### combined

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1296 | 6 | 3/3 | 6.137 / 9.065 / 10.256 / 11.574, 6.131 / 9.087 / 10.276 / 11.159, 6.197 / 9.080 / 10.153 / 11.117 | 0, 0, 0 | 0, 0, 0 | 30.814, 30.622, 30.478 | 1828.8, 1830.4, 1830.3 |
| 1440 | 6 | 3/3 | 6.763 / 10.027 / 11.401 / 13.193, 6.614 / 9.886 / 11.535 / 12.079, 6.851 / 10.147 / 11.584 / 12.699 | 0, 0, 0 | 0, 0, 0 | 30.627, 30.69, 30.761 | 2248.1, 2248.2, 2248.8 |

### isolated

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1440 | 6 | 3/3 | 10.549 / 12.931 / 13.801 / 14.226, 10.256 / 12.308 / 13.123 / 13.457, 10.355 / 12.474 / 13.183 / 13.906 | 0, 0, 0 | 0, 0, 0 | 30.934, 30.912, 30.965 | 3995.8, 4018.4, 4017.0 |

### scaling

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1440 | 6 | 3/3 | 6.666 / 10.168 / 11.332 / 12.850, 6.784 / 9.950 / 11.815 / 12.965, 6.782 / 9.922 / 11.813 / 12.401 | 0, 0, 0 | 0, 0, 0 | 30.623, 30.648, 30.919 | 2227.7, 2238.0, 2238.5 |
| 1728 | 6 | 2/3 | 8.794 / 14.861 / 16.567 / 19.791, 8.960 / 15.399 / 17.953 / 20.949, 8.866 / 15.156 / 17.994 / 20.843 | 0, 0, 0 | 0, 0, 0 | 30.737, 30.594, 30.926 | 3348.1, 3314.9, 3345.6 |
| 1920 | 6 | 0/3 | 12.193 / 19.054 / 22.722 / 26.506, 11.959 / 20.297 / 22.848 / 24.775, 12.130 / 20.828 / 23.210 / 26.087 | 0, 76, 81 | 355, 942, 317 | 30.661, 30.841, 30.563 | 4237.0, 4226.6, 4235.2 |

### middle

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1536 | 6 | 3/3 | 7.355 / 12.495 / 14.248 / 16.099, 7.111 / 12.063 / 14.047 / 16.564, 7.136 / 12.387 / 14.430 / 15.621 | 0, 0, 0 | 0, 0, 0 | 30.772, 30.92, 30.976 | 2536.9, 2543.1, 2542.0 |
| 1632 | 6 | 3/3 | 8.045 / 13.586 / 15.315 / 17.251, 7.909 / 13.294 / 15.131 / 16.479, 7.698 / 13.521 / 14.970 / 17.442 | 0, 0, 0 | 0, 0, 0 | 30.996, 30.883, 30.71 | 2889.1, 2879.1, 2864.6 |

### capped

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 960 | 2 | 0/3 | 8.127 / 9.966 / 10.495 / 10.755, 7.675 / 9.180 / 9.685 / 10.033, 7.804 / 9.411 / 10.123 / 10.504 | 0, 0, 0 | 0, 0, 0 | 30.81, 30.114, 30.229 | 1913.9, 1816.1, 1921.8 |

### unlimited

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 960 | 2 | 0/3 | 9.650 / 21.438 / 25.811 / 28.721, 9.635 / 20.155 / 21.979 / 23.094, 8.616 / 19.578 / 21.705 / 23.845 | 0, 0, 0 | 0, 0, 0 | 30.547, 30.147, 30.085 | 3537.7, 3569.1, 2963.8 |

### capped-early

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 960 | 2 | 0/3 | 7.782 / 9.539 / 10.251 / 10.648, 7.805 / 9.517 / 10.074 / 10.407, 7.888 / 9.387 / 10.132 / 10.513 | 0, 0, 0 | 0, 0, 0 | 30.284, 30.302, 30.461 | 1914.8, 1921.8, 1922.7 |

### five-minute

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1440 | 6 | 1/1 | 6.648 / 9.912 / 11.424 / 13.308 | 0 | 0 | 26.064 | 2343.3 |

### link-1440

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1440 | 6 | 1/1 | 6.685 / 9.910 / 11.257 / 12.765 | 0 | 0 | 30.31 | 2325.8 |

### link-1440-long

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1440 | 6 | 0/1 | – | – | – | – | – |

### link-1200

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1200 | 6 | 1/1 | 6.009 / 8.968 / 10.315 / 11.794 | 0 | 0 | 26.772 | 1649.6 |

### link-1152

| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | Server UDP drops | Min send margin ms | Server tx Mbit/s |
| ---: | ---: | ---: | --- | --- | --- | --- | --- |
| 1152 | 6 | 1/1 | 4.732 / 7.474 / 8.551 / 15.198 | 0 | 0 | 30.781 | 1474.8 |
